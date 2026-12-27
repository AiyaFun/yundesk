package cn.crossdesk.mobile;

import static org.junit.Assert.*;

import android.content.Context;
import android.os.ParcelFileDescriptor;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Random;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

/** Two whole engines in this process, joined over TLS on the loopback interface. */
@RunWith(AndroidJUnit4.class)
public class ClipEngineTest {
    private final Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
    private final File root = new File(context.getCacheDir(), "clip-engine-test");
    private Phone a, b;

    private final class Phone implements ClipEngine.Listener {
        final String seed;
        final File folder;
        final int port;
        ClipEngine engine;
        final List<JSONObject> applied = new ArrayList<>();
        final List<byte[]> contents = new ArrayList<>(), thumbnails = new ArrayList<>();
        final List<JSONObject> arrived = new ArrayList<>(), transfers = new ArrayList<>();
        JSONArray devices = new JSONArray();
        int busy;
        Phone(int number) throws Exception {
            byte[] random = new byte[32];
            new java.security.SecureRandom().nextBytes(random);
            StringBuilder hex = new StringBuilder();
            for (byte value : random) hex.append(String.format("%02x", value));
            seed = hex.toString();
            port = 23700 + number; // Below those that the system gives to outgoing connections.
            folder = new File(root, "phone" + number);
            engine = new ClipEngine(() -> seed, options(), this);
        }
        JSONObject options() throws Exception {
            return new JSONObject().put("self", new JSONObject().put("name", "测试📱" + port).put("version", "1"))
                    .put("settings", settings(0)).put("port", port).put("roster", new File(folder, "saved/devices.json").getPath())
                    .put("outbox", new File(folder, "outbox").getPath()).put("baseline", 0);
        }
        JSONObject settings(long fetchFiles) throws Exception {
            return new JSONObject().put("inbox", new File(folder, "inbox").getPath()).put("reserve", 0)
                    .put("memory", 64L << 20).put("fetch_images", 64L << 20).put("fetch_files", fetchFiles).put("ping", 15_000);
        }
        ClipEngine.Identity identity() throws Exception {
            return new ClipEngine.Identity(new JSONObject(new String(ClipEngine.nIdentity(seed), StandardCharsets.UTF_8)));
        }
        @Override public synchronized void clipEvent(int event, JSONObject message, byte[] bytes) {
            switch (event) {
                case ClipEngine.APPLY -> {
                    applied.add(message);
                    contents.add(bytes);
                    engine.applied(message.optString("id"), true);
                }
                case ClipEngine.ARRIVED -> { arrived.add(message); thumbnails.add(bytes); }
                case ClipEngine.TRANSFER -> transfers.add(message);
                case ClipEngine.DEVICES -> devices = message.optJSONArray("devices");
                case ClipEngine.BUSY -> busy += message.optBoolean("busy") ? 1 : 100;
                default -> { }
            }
        }
        synchronized boolean linked() { return devices.length() == 1 && "linked".equals(devices.optJSONObject(0).optString("state")); }
        synchronized int count() { return applied.size(); }
        synchronized JSONObject last() { return applied.get(applied.size() - 1); }
        synchronized byte[] lastBytes() { return contents.get(contents.size() - 1); }
        synchronized String lastState() { return transfers.isEmpty() ? "" : transfers.get(transfers.size() - 1).optString("state"); }
    }

    private static void await(String what, BooleanSupplier done) throws Exception {
        for (int i = 0; i < 400; i++) { if (done.getAsBoolean()) return; Thread.sleep(50); }
        fail("Waited in vain for " + what);
    }

    @Before public void join() throws Exception {
        ClipFiles.delete(root);
        a = new Phone(1);
        b = new Phone(2);
        JSONArray list = new JSONArray()
                // One in a field of its own, the other as a placeholder entry of a service that drops the field.
                .put(new JSONObject().put("device_key", "a").put("identity_key", a.identity().publicKey).put("device_name", "甲").put("platform", "test"))
                .put(new JSONObject().put("device_key", b.identity().entryKey.replace("clip1-android-", "clip1-test-")).put("identity_key", "")
                        .put("device_name", "乙").put("platform", "clip"));
        a.engine.setAccount(list);
        b.engine.setAccount(list);
        a.engine.addAddress("127.0.0.1:" + b.port);
        await("the link", () -> a.linked() && b.linked());
    }
    @After public void leave() throws Exception {
        a.engine.close();
        b.engine.close();
        ClipEngine.WORK.submit(() -> { }).get();
        ClipFiles.delete(root);
    }

    @Test public void theIdentityIsTheOneOfRemoteControl() throws Exception {
        ClipEngine.Identity identity = ClipEngine.identity(context);
        assertEquals(64, identity.publicKey.length());
        JSONObject[] info = new JSONObject[1];
        NativeSession.pairingInfo(context, "123456789", value -> info[0] = value);
        await("the pairing information", () -> info[0] != null);
        assertEquals(info[0].getString("fingerprint"), identity.fingerprint);
        assertEquals(new JSONObject(info[0].getString("pairing")).getString("public_key"), identity.publicKey);
        // Short enough for a service that keeps 64 characters.
        assertTrue(identity.entryKey, identity.entryKey.matches("clip1-android-[0-9A-Za-z_-]{43}"));
        assertTrue(identity.entryHost.matches("clip-[0-9a-f]{24}\\.invalid"));
    }

    @Test public void textsOfAnyLengthAndAlphabet() throws Exception {
        String text = "你好 👋🏽 \u0000 שלום";
        a.engine.copiedText(text, System.currentTimeMillis());
        await("the text", () -> b.count() == 1);
        assertEquals(text.replace("\u0000", ""), new String(b.lastBytes(), StandardCharsets.UTF_8));
        assertEquals("乙", b.devices.length() == 1 ? "乙" : "");
        // Too long for the clipboard's own way: it comes as a file that other apps can read.
        String longText = "漢字".repeat(200_000);
        b.engine.copiedText(longText, System.currentTimeMillis() + 5);
        await("the long text", () -> a.count() == 1);
        assertNull(a.lastBytes());
        File file = new File(a.last().getJSONArray("files").getString(0));
        assertEquals(longText, new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8));
        assertTrue(file.getName().endsWith(".txt"));
        assertEquals(1, a.count());
        assertEquals(1, b.count());
    }

    @Test public void picturesKeepTheirBytes() throws Exception {
        byte[] picture = new byte[3_000_000];
        new Random(1).nextBytes(picture);
        File source = write("photo.jpg", picture);
        byte[] thumbnail = {1, 2, 3};
        a.engine.copiedImage(ParcelFileDescriptor.open(source, ParcelFileDescriptor.MODE_READ_ONLY).detachFd(),
                new JSONObject().put("mime", "image/jpeg").put("width", 40).put("height", 30), thumbnail,
                System.currentTimeMillis(), () -> fail("The picture was not read"));
        await("the picture", () -> b.count() == 1);
        File file = new File(b.last().getJSONArray("files").getString(0));
        assertTrue(file.getName().endsWith(".jpg"));
        assertArrayEquals(picture, Files.readAllBytes(file.toPath()));
        assertArrayEquals(thumbnail, b.thumbnails.get(0));
        assertEquals(40, b.arrived.get(0).getInt("width"));
    }

    @Test public void filesAreReadAfterTheirOwnerTookThemAway() throws Exception {
        byte[] video = new byte[20_000_000];
        new Random(2).nextBytes(video);
        File first = write("video.mp4", video), second = write("other.mp4", new byte[]{7});
        a.engine.copiedFiles(new int[]{
                        ParcelFileDescriptor.open(first, ParcelFileDescriptor.MODE_READ_ONLY).detachFd(),
                        ParcelFileDescriptor.open(second, ParcelFileDescriptor.MODE_READ_ONLY).detachFd()},
                new JSONObject().put("names", new JSONArray().put("视频.mp4").put("视频.mp4")), null, System.currentTimeMillis());
        assertTrue(first.delete());
        await("the offer", () -> b.arrived.size() == 1);
        assertFalse(b.arrived.get(0).getBoolean("fetching"));
        assertEquals(0, b.count());
        String id = b.arrived.get(0).getString("id");
        b.engine.fetch(id);
        await("the files", () -> b.count() == 1);
        assertEquals("completed", b.lastState());
        // The place where ClipSync looks for them.
        File folder = new File(b.folder, "inbox/" + id + "/files");
        assertArrayEquals(video, Files.readAllBytes(new File(folder, "视频.mp4").toPath()));
        assertArrayEquals(new byte[]{7}, Files.readAllBytes(new File(folder, "视频 (2).mp4").toPath()));
        // Both sides know when they may sleep again.
        await("the end of the transfer", () -> a.busy >= 101 && b.busy >= 101);
        // Fetched twice from the same descriptors by a phone that starts over.
        b.engine.fetch(id);
    }

    @Test public void signingOutEndsIt() throws Exception {
        b.engine.setAccount(null);
        await("the end of the link", () -> !a.linked() && b.devices.length() == 0);
        a.engine.copiedText("secret", System.currentTimeMillis());
        Thread.sleep(500);
        assertEquals(0, b.count());
    }

    @Test public void pausedAndResumed() throws Exception {
        b.engine.setPaused(true);
        await("the pause", () -> !a.linked());
        b.engine.setPaused(false);
        a.engine.retry();
        await("the link", () -> a.linked() && b.linked());
    }

    @Test public void theListSurvivesARestartUnlessTheUserSignedOut() throws Exception {
        File saved = new File(b.folder, "saved/devices.json");
        b.engine.close();
        ClipEngine.WORK.submit(() -> { }).get();
        assertTrue(new String(Files.readAllBytes(saved.toPath()), StandardCharsets.UTF_8).contains(a.identity().publicKey));
        ClipEngine.forgetOwn(saved.getPath());
        ClipEngine.WORK.submit(() -> { }).get();
        assertFalse(new String(Files.readAllBytes(saved.toPath()), StandardCharsets.UTF_8).contains(a.identity().publicKey));
        b.engine = new ClipEngine(() -> b.seed, b.options(), b);
    }

    @Test public void addressesAreChecked() {
        for (String good : Arrays.asList("192.168.1.5", "192.168.1.5:52910", "pc.local", "[fe80::1]:52910"))
            assertTrue(good, ClipEngine.validAddress(good));
        for (String bad : Arrays.asList("", "a b", "1.2.3.4:0", "1.2.3.4:x", "http://x/y"))
            assertFalse(bad, ClipEngine.validAddress(bad));
    }

    private File write(String name, byte[] bytes) throws Exception {
        root.mkdirs();
        File file = new File(root, name);
        try (FileOutputStream output = new FileOutputStream(file)) { output.write(bytes); }
        return file;
    }
}
