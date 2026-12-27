package cn.crossdesk.mobile;

import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;

import android.app.Application;
import android.os.Looper;
import java.io.File;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.attribute.PosixFilePermissions;
import java.time.Duration;
import java.util.List;
import java.util.concurrent.AbstractExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;

/**
 * Which servers and accounts let clipboards travel between networks. The servers are played by
 * test/host/session_identity.cpp, where "someone@example.com" may use the official relay.
 * Needs test/build_host.py.
 */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, application = CrossDeskApplication.class)
public class ClipOtherNetworksTest {
    private static final String OFFICIAL = "yundesk-pub.iyunci.cn:443";
    /** Requests to the account service. Counted, and never sent. */
    private static final class Nowhere extends AbstractExecutorService {
        final AtomicInteger requests = new AtomicInteger();
        @Override public void execute(Runnable task) { requests.incrementAndGet(); }
        @Override public void shutdown() { }
        @Override public List<Runnable> shutdownNow() { return List.of(); }
        @Override public boolean isShutdown() { return false; }
        @Override public boolean isTerminated() { return false; }
        @Override public boolean awaitTermination(long time, TimeUnit unit) { return true; }
    }
    private Application app;
    private ClipSync sync;
    private PublicAccountManager account;
    private Nowhere nowhere;

    @Before public void prepare() throws Exception {
        ClipSyncFlowTest.requireHostLibrary();
        app = RuntimeEnvironment.getApplication();
        ClipSyncFlowTest.set(NativeSession.class, null, "cachedTrustKey", ClipSyncFlowTest.seed());
        ClipSyncFlowTest.set(ClipEngine.class, null, "identity", null);
        ClipSyncFlowTest.set(PublicAccountManager.class, null, "instance", null);
        ClipSyncFlowTest.set(ClipSync.class, null, "instance", null);
        app.getSharedPreferences("settings", 0).edit().putBoolean("networkConsent", true).commit();
        app.getSharedPreferences("clip_sync", 0).edit().clear().commit();
        account = PublicAccountManager.get(app);
        nowhere = new Nowhere();
        ClipSyncFlowTest.set(PublicAccountManager.class, account, "executor", nowhere);
        sync = ClipSync.get(app);
    }
    @After public void leave() throws Exception {
        if (sync != null) sync.setEnabled(false);
        ClipEngine.WORK.submit(() -> { }).get();
    }

    private void signIn(String label, String verified) throws Exception {
        ClipSyncFlowTest.set(PublicAccountManager.class, account, "signedInEmail", label);
        ClipSyncFlowTest.set(PublicAccountManager.class, account, "verifiedEmail", verified);
        ClipSyncFlowTest.set(PublicAccountManager.class, account, "token", label.isEmpty() ? "" : "token");
        Method changed = PublicAccountManager.class.getDeclaredMethod("notifyChanged");
        changed.setAccessible(true);
        changed.invoke(account);
    }
    /** A computer that this phone has met before, and which is somewhere else now. */
    private void start(String server, String relation) throws Exception {
        String key = new JSONObject(new String(ClipEngine.nIdentity(ClipSyncFlowTest.seed()), StandardCharsets.UTF_8)).getString("public_key");
        JSONObject computer = new JSONObject().put("key", key).put("name", "书房的电脑").put("platform", "macos").put("relation", relation)
                .put("meeting", new JSONObject().put("server", server).put("join", "200000001@secret").put("relay", true).toString());
        File roster = new File(app.getNoBackupFilesDir(), "clip-sync/devices.json");
        // The engine reads neither if others could write them.
        Files.createDirectories(roster.getParentFile().toPath(), PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rwx------")));
        Files.write(roster.toPath(), new JSONObject().put("version", 1).put("refreshed", System.currentTimeMillis())
                .put("devices", new JSONArray().put(computer)).toString().getBytes(StandardCharsets.UTF_8));
        Files.setPosixFilePermissions(roster.toPath(), PosixFilePermissions.fromString("rw-------"));
        sync.setEnabled(true);
    }
    private String state() {
        try { return (String) ClipSyncFlowTest.get(ClipSync.class, sync, "signIn"); }
        catch (Exception error) { throw new IllegalStateException(error); }
    }
    private void await(String state) throws Exception {
        // The local network gets ten seconds, and the engine looks every five.
        for (int i = 0; i < 1000 && !state.equals(state()); i++) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(20));
            Thread.sleep(20);
        }
        assertEquals(state, state());
    }

    @Test public void theOfficialServiceIsOpenToOneAccountWhileItIsSignedIn() throws Exception {
        signIn("someone", "someone@example.com");
        start(OFFICIAL, "own");
        ClipSyncFlowTest.settle();
        assertEquals("off", state()); // The switch is off at first.
        assertFalse(sync.otherNetworks());
        int before = nowhere.requests.get();
        sync.setOtherNetworks(true);
        assertEquals(before + 1, nowhere.requests.get()); // The service hears where the phone is.
        await("ready");
        assertEquals("", sync.otherNetworksTrouble());
        assertTrue(new File(app.getNoBackupFilesDir(), "trusted-roots.pem").length() > 0);
        // Somebody else, who has chosen the address as a nickname.
        signIn("someone@example.com", "other@example.com");
        await("closed");
        assertFalse(sync.otherNetworksTrouble().isEmpty());
        signIn("someone", "someone@example.com");
        await("ready");
        signIn("", "");
        await("idle"); // The devices of the account are gone as well.
        assertTrue(sync.devices().isEmpty());
    }

    @Test public void aRefusalIsShownAndOwnServersNeedNoAccount() throws Exception {
        start("refused.example:9099", "paired");
        sync.setOtherNetworks(true);
        await("refused");
        assertFalse(sync.otherNetworksTrouble().isEmpty());
        assertEquals(0, nowhere.requests.get());
        // Off means off.
        sync.setOtherNetworks(false);
        await("off");
        assertEquals("", sync.otherNetworksTrouble());
    }

    @Test public void aSessionFromAnOlderVersionCountsForNothingUntilTheServiceHasBeenAsked() throws Exception {
        app.getSharedPreferences("public_account", 0).edit().clear().putString("uid", "u1").putString("email", "someone@example.com")
                .putString("token_fallback", "token").commit();
        ClipSyncFlowTest.set(PublicAccountManager.class, null, "instance", null);
        PublicAccountManager old = PublicAccountManager.get(app);
        ClipSyncFlowTest.set(PublicAccountManager.class, old, "executor", nowhere);
        ClipSyncFlowTest.set(PublicAccountManager.class, old, "token", "token");
        ClipSyncFlowTest.set(PublicAccountManager.class, old, "signedInEmail", "someone@example.com");
        assertTrue(old.isSignedIn());
        assertEquals("", old.verifiedEmail());
        JSONObject user = new JSONObject().put("uid", "u2").put("identities", new JSONArray()
                .put(new JSONObject().put("provider", "email").put("display", "someone@example.com")));
        old.takeVerifiedEmail("u1", user); // Of another account.
        assertEquals("", old.verifiedEmail());
        old.takeVerifiedEmail("u1", user.put("uid", "u1"));
        assertEquals("someone@example.com", old.verifiedEmail());
        assertEquals("someone@example.com", app.getSharedPreferences("public_account", 0).getString("verified_email", ""));
    }

    @Test public void onlyCheckedAddressesCount() throws Exception {
        assertTrue(ClipEngine.officialAllowed(" SomeOne@Example.com "));
        for (String other : new String[]{"", "someone", "other@example.com", "s***e@example.com"}) assertFalse(ClipEngine.officialAllowed(other));
        JSONObject user = new JSONObject().put("nickname", "someone@example.com").put("identities", new JSONArray()
                .put(new JSONObject().put("provider", "wechat").put("display", "someone@example.com")));
        assertEquals("", PublicAccountManager.verifiedEmail(user));
        user.getJSONArray("identities").put(new JSONObject().put("provider", "email").put("display", "other@example.com"));
        assertEquals("other@example.com", PublicAccountManager.verifiedEmail(user));
        assertEquals("", PublicAccountManager.verifiedEmail(null));
    }
}
