package cn.crossdesk.mobile;

import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;

import android.app.Application;
import android.app.Notification;
import android.app.NotificationManager;
import android.app.Service;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Intent;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.PersistableBundle;
import android.provider.OpenableColumns;
import android.view.View;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.time.Duration;
import java.util.ArrayList;
import java.util.List;
import java.util.Random;
import java.util.function.BooleanSupplier;
import org.json.JSONArray;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Assume;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.android.controller.ServiceController;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.annotation.RealObject;
import org.robolectric.shadows.ShadowParcelFileDescriptor;

/**
 * This phone and a computer, joined over TLS on the loopback interface: the real engine, bridge,
 * service, clipboard code and notifications on Android's own classes. Needs test/build_host.py.
 */
@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35, application = CrossDeskApplication.class, shadows = {ClipSyncFlowTest.Descriptors.class, ClipSyncFlowTest.Clipboard.class})
public class ClipSyncFlowTest {
    // Below the ports that systems hand out to outgoing connections, any of which
    // may be in use. Random, so that two checkouts can be tested at the same time.
    private static int nextPort = 20000 + new Random().nextInt(10000);
    private Application app;
    private ClipSync sync;
    private ServiceController<ClipSyncService> service;
    private Computer computer;
    private File folder;
    private JSONArray list;

    private void tellPhone() throws Exception { ((ClipEngine) get(ClipSync.class, sync, "engine")).setAccount(list); }

    /** The other side: an engine without anything around it. */
    static final class Computer implements ClipEngine.Listener {
        final String seed = seed();
        final int port = nextPort++;
        final ClipEngine engine;
        final List<JSONObject> applied = new ArrayList<>(), arrived = new ArrayList<>();
        final List<byte[]> contents = new ArrayList<>(), thumbnails = new ArrayList<>();
        boolean linked;
        Computer(File folder) throws Exception {
            JSONObject settings = new JSONObject().put("inbox", new File(folder, "inbox").getPath()).put("reserve", 0);
            engine = new ClipEngine(() -> seed, new JSONObject().put("self", new JSONObject().put("name", "书房的电脑"))
                    .put("settings", settings).put("port", port).put("roster", new File(folder, "saved/devices.json").getPath())
                    .put("outbox", new File(folder, "outbox").getPath()), this);
        }
        @Override public void clipEvent(int event, JSONObject message, byte[] bytes) {
            if (event == ClipEngine.APPLY) {
                applied.add(message);
                contents.add(bytes);
                engine.applied(message.optString("id"), true);
            } else if (event == ClipEngine.ARRIVED) {
                arrived.add(message);
                thumbnails.add(bytes);
            } else if (event == ClipEngine.DEVICES) {
                JSONArray devices = message.optJSONArray("devices");
                linked = devices.length() == 1 && "linked".equals(devices.optJSONObject(0).optString("state"));
            }
        }
        String text() { return contents.isEmpty() ? null : new String(contents.get(contents.size() - 1), StandardCharsets.UTF_8); }
        byte[] file(int index) throws Exception {
            JSONArray files = applied.get(applied.size() - 1).getJSONArray("files");
            return Files.readAllBytes(new File(files.getString(index)).toPath());
        }
        /** As a service lists it that drops unknown fields: the key is in the entry's name. */
        JSONObject entry() throws Exception {
            // Phones are not dialled at an address that was typed in, so it must not look like one.
            String name = new JSONObject(new String(ClipEngine.nIdentity(seed), StandardCharsets.UTF_8)).getString("entry_key")
                    .replace("clip1-android-", "clip1-macos-");
            assertTrue(name, name.length() <= 64);
            return new JSONObject().put("device_key", name).put("identity_key", "").put("device_name", "书房的电脑").put("platform", "clip");
        }
    }

    /** An app with documents that only it may open by itself. */
    public static final class Gallery extends ContentProvider {
        static File file;
        static String type = "video/mp4", name = "VID 1.mp4";
        @Override public boolean onCreate() { return true; }
        @Override public String getType(Uri uri) { return type; }
        @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
            return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY);
        }
        @Override public Cursor query(Uri uri, String[] columns, String selection, String[] arguments, String order) {
            MatrixCursor cursor = new MatrixCursor(new String[]{OpenableColumns.DISPLAY_NAME});
            cursor.addRow(new Object[]{name});
            return cursor;
        }
        @Override public Uri insert(Uri uri, ContentValues values) { return null; }
        @Override public int delete(Uri uri, String selection, String[] arguments) { return 0; }
        @Override public int update(Uri uri, ContentValues values, String selection, String[] arguments) { return 0; }
    }

    /** The part of the phone's gallery that YunDesk uses. */
    public static final class Media extends ContentProvider {
        static final java.util.Map<String, File> pictures = new java.util.concurrent.ConcurrentHashMap<>();
        static File folder;
        static int count;
        @Override public boolean onCreate() { return true; }
        @Override public String getType(Uri uri) { return "image/png"; }
        @Override public Uri insert(Uri uri, ContentValues values) {
            Uri added = uri.buildUpon().appendPath(String.valueOf(++count)).build();
            pictures.put(added.toString(), new File(folder, "media" + count));
            return added;
        }
        @Override public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
            File file = pictures.get(uri.toString());
            if (file == null) throw new FileNotFoundException();
            return ParcelFileDescriptor.open(file, ParcelFileDescriptor.parseMode(mode));
        }
        @Override public int delete(Uri uri, String selection, String[] arguments) { return pictures.remove(uri.toString()) == null ? 0 : 1; }
        @Override public int update(Uri uri, ContentValues values, String selection, String[] arguments) { return 1; }
        @Override public Cursor query(Uri uri, String[] columns, String selection, String[] arguments, String order) { return null; }
    }

    /** Handing a descriptor to native code needs a part of Android that is not in the JVM. */
    @Implements(ParcelFileDescriptor.class)
    public static class Descriptors extends ShadowParcelFileDescriptor {
        // The engine closes the descriptor. Java must not do so earlier.
        private static final List<Object> KEPT = new ArrayList<>();
        @RealObject private ParcelFileDescriptor real;
        @Implementation protected int detachFd() {
            java.io.FileDescriptor file = real.getFileDescriptor();
            KEPT.add(this);
            KEPT.add(real);
            KEPT.add(file);
            return org.robolectric.util.ReflectionHelpers.getField(file, "fd");
        }
    }

    /** Like the clipboard of a phone that drops what comes from the background, and tells it nothing. */
    @Implements(ClipboardManager.class)
    public static class Clipboard extends org.robolectric.shadows.ShadowClipboardManager {
        static boolean background;
        static int late; // So many more attempts are dropped although a window is in front.
        static int dropped;
        @Implementation protected void setPrimaryClip(ClipData clip) {
            if (background || late > 0) { ++dropped; if (!background) --late; return; }
            super.setPrimaryClip(clip);
        }
        @Implementation protected android.content.ClipDescription getPrimaryClipDescription() {
            return background ? null : super.getPrimaryClipDescription();
        }
        @Implementation protected ClipData getPrimaryClip() { return background ? null : super.getPrimaryClip(); }
    }

    static String seed() {
        byte[] random = new byte[32];
        new java.security.SecureRandom().nextBytes(random);
        StringBuilder hex = new StringBuilder();
        for (byte value : random) hex.append(String.format("%02x", value));
        return hex.toString();
    }
    static JSONObject entry(String seed, String device, String name) throws Exception {
        String key = new JSONObject(new String(ClipEngine.nIdentity(seed), StandardCharsets.UTF_8)).getString("public_key");
        return new JSONObject().put("device_key", device).put("identity_key", key).put("device_name", name).put("platform", "macos");
    }
    static void set(Class<?> type, Object target, String name, Object value) throws Exception {
        Field field = type.getDeclaredField(name);
        field.setAccessible(true);
        field.set(target, value);
    }
    static Object get(Class<?> type, Object target, String name) throws Exception {
        Field field = type.getDeclaredField(name);
        field.setAccessible(true);
        return field.get(target);
    }
    static void await(String what, BooleanSupplier done) throws Exception {
        for (int i = 0; i < 700; i++) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(20));
            if (done.getAsBoolean()) return;
            Thread.sleep(20);
        }
        fail("Waited in vain for " + what);
    }
    static void settle() throws Exception {
        for (int i = 0; i < 25; i++) { shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(20)); Thread.sleep(20); }
    }
    static void requireHostLibrary() {
        Assume.assumeTrue("Run test/build_host.py first",
                new File(System.getProperty("yundesk.host"), System.mapLibraryName("crossdesk_android")).isFile());
    }

    @Before public void join() throws Exception {
        requireHostLibrary();
        app = RuntimeEnvironment.getApplication();
        Clipboard.background = false;
        Clipboard.late = Clipboard.dropped = 0;
        ClipPictures.clock = System::currentTimeMillis;
        folder = Files.createTempDirectory("clip-computer").toFile();
        // Each test gets a new phone. The key store of Android does not exist here.
        String seed = seed();
        set(NativeSession.class, null, "cachedTrustKey", seed);
        set(ClipEngine.class, null, "identity", null);
        set(PublicAccountManager.class, null, "instance", null);
        set(ClipSync.class, null, "instance", null);
        app.getSharedPreferences("settings", 0).edit().putBoolean("networkConsent", true).commit();
        app.getSharedPreferences("clip_sync", 0).edit().clear().commit();
        sync = ClipSync.get(app);
        computer = new Computer(folder);
        sync.setEnabled(true);
        service = Robolectric.buildService(ClipSyncService.class).create();
        assertEquals(Service.START_STICKY, service.get().onStartCommand(new Intent(), 0, 1));
        // What the account service would have told both of them. Nobody is signed in here.
        list = new JSONArray().put(computer.entry()).put(entry(seed, "phone", "手机"));
        tellPhone();
        computer.engine.setAccount(list);
        assertTrue(sync.addAddress("127.0.0.1:" + computer.port));
        await("the link", () -> computer.linked && sync.linked() == 1);
        // Clips get the time of the test's own clock.
        Thread.sleep(5);
        sync.setFocused(true);
        settle();
    }
    @After public void leave() throws Exception {
        if (computer == null) return;
        sync.setEnabled(false);
        service.destroy();
        computer.engine.close();
        ClipEngine.WORK.submit(() -> { }).get();
        ClipFiles.delete(folder);
    }

    private ClipboardManager clipboard() { return app.getSystemService(ClipboardManager.class); }
    /** As another app does it. The stamp is what Android's clipboard service adds. */
    private void copy(ClipData clip) {
        org.robolectric.util.ReflectionHelpers.callInstanceMethod(clip.getDescription(), "setTimestamp",
                org.robolectric.util.ReflectionHelpers.ClassParameter.from(long.class, System.currentTimeMillis()));
        ((ClipReader.Sink) sync).clip(clip);
    }
    private Notification received() { return shadowOf(app.getSystemService(NotificationManager.class)).getNotification(ClipNotices.RECEIVED); }

    @Test public void aTextFromTheComputerCanBePastedAndDoesNotGoBack() throws Exception {
        computer.engine.copiedText("你好 👋", System.currentTimeMillis());
        await("the text", () -> clipboard().getPrimaryClip() != null
                && "你好 👋".contentEquals(String.valueOf(clipboard().getPrimaryClip().getItemAt(0).getText())));
        assertEquals("书房的电脑", sync.cards().get(0).device);
        assertTrue(sync.cards().get(0).written);
        // Texts do not disturb.
        assertNull(received());
        // The phone sees its own writing, and once more after a keyboard has put it back without the mark.
        sync.reader().readNow();
        copy(ClipData.newPlainText("keyboard", "你好 👋"));
        settle();
        assertEquals(0, computer.applied.size());
    }

    @Test public void whatIsCopiedOnThePhoneArrivesUnlessItIsPrivate() throws Exception {
        copy(ClipData.newPlainText("label", "from the phone"));
        await("the text", () -> "from the phone".equals(computer.text()));
        ClipData password = ClipData.newPlainText("label", "hunter2");
        PersistableBundle extras = new PersistableBundle();
        extras.putBoolean("android.content.extra.IS_SENSITIVE", true);
        password.getDescription().setExtras(extras);
        copy(password);
        copy(ClipSync.fromSession(ClipData.newPlainText("YunDesk", "from a customer's computer")));
        settle();
        assertEquals(1, computer.applied.size());
        // Older than what the computer knows: from before the service was started again.
        ClipData old = ClipData.newPlainText("label", "yesterday");
        org.robolectric.util.ReflectionHelpers.callInstanceMethod(old.getDescription(), "setTimestamp",
                org.robolectric.util.ReflectionHelpers.ClassParameter.from(long.class, System.currentTimeMillis() - 86_400_000));
        ((ClipReader.Sink) sync).clip(old);
        settle();
        assertEquals(1, computer.applied.size());
        copy(ClipData.newPlainText("label", "and again"));
        await("the next text", () -> "and again".equals(computer.text()));
    }

    @Test public void aLongTextIsHandedOverAsADocument() throws Exception {
        String text = "漢字".repeat(150_000);
        computer.engine.copiedText(text, System.currentTimeMillis());
        await("the text", () -> clipboard().getPrimaryClip() != null && clipboard().getPrimaryClip().getItemAt(0).getUri() != null);
        ClipData clip = clipboard().getPrimaryClip();
        assertNull(clip.getItemAt(0).getText());
        assertTrue(clip.getDescription().hasMimeType("text/plain"));
        try (InputStream input = app.getContentResolver().openInputStream(clip.getItemAt(0).getUri())) {
            assertEquals(text, new String(input.readAllBytes(), StandardCharsets.UTF_8));
        }
    }

    @Test public void aPictureArrivesWithASilentNotification() throws Exception {
        byte[] picture = new byte[400_000];
        new Random(3).nextBytes(picture);
        File source = new File(folder, "shot.png");
        Files.write(source.toPath(), picture);
        byte[] thumbnail = android.util.Base64.decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==", 0);
        computer.engine.copiedImage(ParcelFileDescriptor.open(source, ParcelFileDescriptor.MODE_READ_ONLY).detachFd(),
                new JSONObject().put("mime", "image/png").put("width", 1).put("height", 1), thumbnail, System.currentTimeMillis(), () -> { });
        await("the picture", () -> !sync.cards().isEmpty() && sync.cards().get(0).available());
        ClipData clip = clipboard().getPrimaryClip();
        assertTrue(clip.getDescription().hasMimeType("image/png"));
        try (InputStream input = app.getContentResolver().openInputStream(clip.getItemAt(0).getUri())) {
            assertArrayEquals(picture, input.readAllBytes());
        }
        Notification notification = received();
        assertEquals(Notification.VISIBILITY_PRIVATE, notification.visibility);
        assertFalse(String.valueOf(notification.publicVersion.extras.getCharSequence(Notification.EXTRA_TEXT)).contains("电脑"));
        assertNotNull(notification.getLargeIcon());
        assertEquals(NotificationManager.IMPORTANCE_LOW, app.getSystemService(NotificationManager.class)
                .getNotificationChannel(notification.getChannelId()).getImportance());
        assertEquals(3, notification.actions.length); // Copy, share, and the leave to do without them.
        // Chat apps do not take pictures from the clipboard, so a tap offers them the picture.
        tapShares("image/png", picture);
        // It is not sent back either.
        sync.reader().readNow();
        settle();
        assertEquals(0, computer.applied.size());
    }

    @Test public void aVideoWaitsUntilTheUserWantsIt() throws Exception {
        byte[] video = new byte[27_000_000]; // Up to 25 MB would come at once.
        new Random(4).nextBytes(video);
        File source = new File(folder, "holiday.mp4");
        Files.write(source.toPath(), video);
        computer.engine.copiedFiles(new int[]{ParcelFileDescriptor.open(source, ParcelFileDescriptor.MODE_READ_ONLY).detachFd()},
                new JSONObject().put("names", new JSONArray().put("holiday.mp4")).put("duration", 61_000), null, System.currentTimeMillis());
        await("the offer", () -> sync.cards().size() == 1);
        ClipSync.Card card = sync.cards().get(0);
        assertEquals(ClipSync.Card.State.OFFERED, card.state);
        assertEquals("holiday.mp4", card.title());
        assertEquals("26 MB · 1:01", ClipNotices.detail(card));
        assertEquals(1, received().actions.length);
        assertNull(sync.shareIntent(card.id));
        // The button in the notification.
        received().actions[0].actionIntent.send();
        Intent pressed = shadowOf(app).getNextStartedService();
        while (pressed != null && !ClipSyncService.FETCH.equals(pressed.getAction())) pressed = shadowOf(app).getNextStartedService();
        service.get().onStartCommand(pressed, 0, 2);
        await("the video", card::available);
        assertArrayEquals(video, Files.readAllBytes(card.files.get(0).toPath()));
        Intent share = sync.shareIntent(card.id).getParcelableExtra(Intent.EXTRA_INTENT, Intent.class);
        assertEquals("video/mp4", share.getType());
        assertEquals((app.getPackageName() + ".clips"), share.getParcelableExtra(Intent.EXTRA_STREAM, Uri.class).getAuthority());
        assertNotEquals(0, share.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION);
        await("the notice", () -> received().actions.length == 3);
        tapShares("video/mp4", video);
    }
    /** What a tap on the notice gives to the app that the user chooses. */
    private void tapShares(String type, byte[] contents) throws Exception {
        assertTrue(String.valueOf(received().extras.getCharSequence(Notification.EXTRA_TEXT)).contains(type.startsWith("image/")
                ? L10n.tr("可以直接粘贴；粘贴不了就点一下发送") : L10n.tr("点一下，选择发到哪个 App")));
        Intent chooser = shadowOf(received().contentIntent).getSavedIntent();
        assertEquals(Intent.ACTION_CHOOSER, chooser.getAction());
        Intent send = chooser.getParcelableExtra(Intent.EXTRA_INTENT, Intent.class);
        assertEquals(Intent.ACTION_SEND, send.getAction());
        assertEquals(type, send.getType());
        Uri uri = send.getParcelableExtra(Intent.EXTRA_STREAM, Uri.class);
        // Without these the other app is not allowed to open it.
        assertEquals(uri, send.getClipData().getItemAt(0).getUri());
        assertNotEquals(0, send.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION);
        assertNotEquals(0, chooser.getFlags() & Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try (InputStream input = app.getContentResolver().openInputStream(uri)) { assertArrayEquals(contents, input.readAllBytes()); }
    }

    /** The second one failed on a phone: Android kept the leave to read the first file. */
    @Test public void oneFileAfterTheOtherCanBeSent() throws Exception {
        List<Intent> taps = new ArrayList<>();
        List<android.app.PendingIntent> notices = new ArrayList<>();
        for (String name : new String[]{"one.pdf", "two.pdf", "three.pdf"}) {
            byte[] contents = name.repeat(1000).getBytes(StandardCharsets.UTF_8);
            File source = new File(folder, name);
            Files.write(source.toPath(), contents);
            computer.engine.copiedFiles(new int[]{ParcelFileDescriptor.open(source, ParcelFileDescriptor.MODE_READ_ONLY).detachFd()},
                    new JSONObject().put("names", new JSONArray().put(name)), null, System.currentTimeMillis());
            await(name, () -> !sync.cards().isEmpty() && name.equals(sync.cards().get(0).title()) && sync.cards().get(0).written);
            tapShares("application/pdf", contents);
            Intent chooser = shadowOf(received().contentIntent).getSavedIntent();
            // What the system looks at when it lets the chooser and the chosen app read the file.
            assertEquals(name, chooser.getClipData().getItemAt(0).getUri().getLastPathSegment());
            // The list of apps is opened anew, instead of what is left of the last time.
            assertNotEquals(0, chooser.getFlags() & Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
            for (android.app.PendingIntent before : notices) assertNotEquals(before, received().contentIntent);
            notices.add(received().contentIntent);
        }
    }

    @Test public void sharedVideosAreReadFromWhereTheyAre() throws Exception {
        Robolectric.setupContentProvider(Gallery.class, "gallery.example");
        byte[] video = new byte[6_000_000];
        new Random(5).nextBytes(video);
        Gallery.file = new File(folder, "gallery.mp4");
        Files.write(Gallery.file.toPath(), video);
        Intent intent = new Intent(Intent.ACTION_SEND_MULTIPLE).setType("video/*").putParcelableArrayListExtra(Intent.EXTRA_STREAM,
                new ArrayList<>(List.of(Uri.parse("content://gallery.example/1"), Uri.parse("content://gallery.example/2"),
                        // Not what another app may ask YunDesk to read.
                        Uri.parse("file:///data/data/" + app.getPackageName() + "/shared_prefs/identities.xml"),
                        Uri.parse("content://" + app.getPackageName() + ".ota/received/x"))));
        ShareActivity window = Robolectric.buildActivity(ShareActivity.class, intent).create().get();
        await("the end of the window", window::isFinishing);
        await("the files", () -> computer.applied.size() == 1);
        assertEquals(2, computer.arrived.get(0).getInt("count"));
        assertArrayEquals(video, computer.file(0));
        assertArrayEquals(video, computer.file(1));
        assertEquals("[\"VID 1.mp4\",\"VID 1 (2).mp4\"]", computer.arrived.get(0).getJSONArray("names").toString());
        // No second copy on the phone.
        File[] left = new File(ClipFiles.root(app), "sending").listFiles();
        assertTrue(left == null || left.length == 0);
    }

    /** Only the size that Android can carry limits it, and the user is told. */
    @Test public void manyFilesAreHandedOverAndTheRestIsNotHidden() throws Exception {
        computer.engine.copiedText("a card", System.currentTimeMillis());
        await("a card", () -> !sync.cards().isEmpty() && sync.cards().get(0).available());
        ClipSync.Card text = sync.cards().get(0);
        ClipSync.Card card = new ClipSync.Card(new JSONObject().put("id", "0123456789abcdef0123456789abcdef").put("kind", "files").put("count", 6001), null);
        File many = new File(ClipFiles.inbox(app), card.id + "/files/many");
        assertTrue(many.mkdirs());
        for (int i = 0; i < 6000; i++) assertTrue(new File(many, "IMG_20261225_" + (100000 + i) + ".jpg").createNewFile());
        card.state = ClipSync.Card.State.READY;
        card.written = true;
        card.files = List.of(many);
        sync.cards().add(0, card);
        assertTrue(sync.copyAgain(card.id));
        Intent chooser = sync.shareIntent(card.id);
        ClipData clip = clipboard().getPrimaryClip();
        assertEquals(6000, card.total);
        assertEquals(card.pasted, clip.getItemCount());
        assertEquals(card.shared, chooser.getParcelableExtra(Intent.EXTRA_INTENT, Intent.class)
                .getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri.class).size());
        assertTrue(card.pasted > 1000 && card.pasted < 6000 && card.shared > 400 && card.shared < card.pasted);
        assertTrue(ClipSync.size(clip) <= ClipSync.CLIP_BYTES + 1000 && ClipSync.size(chooser) <= ClipSync.SHARE_BYTES);
        String detail = ClipNotices.detail(card);
        for (int number : new int[]{card.pasted, card.shared, 6000}) assertTrue(detail, detail.contains(String.valueOf(number)));
        assertTrue(detail, detail.contains(L10n.tr("其余的可以用“保存到下载目录”取得。")));
        // More than the old limit, and all of it.
        for (File file : many.listFiles()) if (Integer.parseInt(file.getName().substring(13, 19)) >= 100300) assertTrue(file.delete());
        assertTrue(sync.copyAgain(card.id));
        assertEquals(300, clipboard().getPrimaryClip().getItemCount());
        assertEquals(300, sync.shareIntent(card.id).getClipData().getItemCount());
        assertEquals("", ClipNotices.rest(card));
        assertEquals("", ClipNotices.rest(text));
    }

    private String pasted() {
        ClipData clip = clipboard().getPrimaryClip();
        return clip == null || clip.getItemAt(0).getText() == null ? "" : clip.getItemAt(0).getText().toString();
    }
    /** YunDesk is not in front, and the system keeps it away from the clipboard. */
    private void receiveInTheBackground(String text) throws Exception {
        sync.setFocused(false);
        Clipboard.background = true;
        computer.engine.copiedText(text, System.currentTimeMillis());
        await("the notice", () -> received() != null
                && text.contentEquals(String.valueOf(received().extras.getCharSequence(Notification.EXTRA_TITLE))));
        assertFalse(sync.cards().get(0).confirmed);
        // It does not claim that the text can be pasted.
        assertEquals(L10n.tr("点一下复制，然后就能粘贴"),
                String.valueOf(received().extras.getCharSequence(Notification.EXTRA_TEXT)));
    }
    @Test public void aTapOnTheNoticeCopiesWhatTheSystemDropped() throws Exception {
        receiveInTheBackground("dropped");
        Intent tap = shadowOf(received().contentIntent).getSavedIntent();
        assertEquals(ClipCopyActivity.class.getName(), tap.getComponent().getClassName());
        // The window is in front, but the system learns of that a moment later.
        Clipboard.background = false;
        Clipboard.late = 4;
        ClipCopyActivity window = Robolectric.buildActivity(ClipCopyActivity.class, tap).setup().get();
        window.onWindowFocusChanged(true);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(1500));
        assertEquals("dropped", pasted());
        assertTrue(window.isFinishing() && sync.cards().get(0).confirmed);
        assertNull(received());
        assertEquals(L10n.tr("可以直接粘贴了"), org.robolectric.shadows.ShadowToast.getTextOfLatestToast());
    }
    @Test public void aCopyThatNeverWorksIsNotCalledOne() throws Exception {
        receiveInTheBackground("never");
        Clipboard.background = false;
        Clipboard.late = 1000;
        ClipCopyActivity window = Robolectric.buildActivity(ClipCopyActivity.class,
                shadowOf(received().contentIntent).getSavedIntent()).setup().get();
        window.onWindowFocusChanged(true);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(3));
        assertTrue(window.isFinishing() && !sync.cards().get(0).confirmed);
        assertEquals(L10n.tr("剪贴板写入失败，请重试"), org.robolectric.shadows.ShadowToast.getTextOfLatestToast());
    }
    @Test public void openingYunDeskPutsItOnTheClipboard() throws Exception {
        receiveInTheBackground("while away");
        Clipboard.background = false;
        sync.setFocused(true);
        await("the text", () -> "while away".equals(pasted()));
        assertNull(received());
        // Not over something that was copied here in the meantime.
        receiveInTheBackground("older");
        Clipboard.background = false;
        copy(ClipData.newPlainText("", "from another app"));
        clipboard().setPrimaryClip(ClipData.newPlainText("", "from another app"));
        sync.setFocused(true);
        settle();
        assertEquals("from another app", pasted());
    }

    private List<View> windows() {
        return ((org.robolectric.shadows.ShadowWindowManagerImpl) org.robolectric.shadow.api.Shadow.extract(app.getSystemService(android.view.WindowManager.class))).getViews();
    }
    @Test public void withLeaveNobodyHasToTapTheNotice() throws Exception {
        // Without it nothing is ever shown over other apps.
        while (shadowOf(app).getNextStartedActivity() != null) { }
        receiveInTheBackground("not allowed");
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(2));
        assertTrue(windows().isEmpty());
        assertNull(shadowOf(app).getNextStartedActivity());
        // But the notice leads to where it is given.
        Notification.Action leave = received().actions[received().actions.length - 1];
        assertEquals(L10n.tr("不点通知，直接粘贴"), String.valueOf(leave.title));
        assertEquals(android.provider.Settings.ACTION_MANAGE_OVERLAY_PERMISSION, shadowOf(leave.actionIntent).getSavedIntent().getAction());
        org.robolectric.shadows.ShadowSettings.setCanDrawOverlays(true);
        receiveInTheBackground("by itself");
        View window = windows().get(windows().size() - 1);
        Clipboard.background = false; // The window has the focus.
        Clipboard.late = 3;
        window.onWindowFocusChanged(true);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(600));
        assertEquals("by itself", pasted());
        assertTrue(sync.cards().get(0).confirmed && windows().isEmpty());
        assertNull(received());
        // The focus goes back even if the system never lets it through.
        receiveInTheBackground("in vain");
        assertEquals(1, windows().size());
        windows().get(0).onWindowFocusChanged(true);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(2));
        assertTrue(windows().isEmpty() && !sync.cards().get(0).confirmed);
        assertNotNull(received());
        // After unlocking it is tried again, but not over what the user has copied since.
        ClipData newer = ClipData.newPlainText("", "copied here");
        Clipboard.background = false;
        clipboard().setPrimaryClip(newer);
        // Afterwards, because the clipboard of the tests puts its own clock on it.
        org.robolectric.util.ReflectionHelpers.callInstanceMethod(newer.getDescription(), "setTimestamp",
                org.robolectric.util.ReflectionHelpers.ClassParameter.from(long.class, System.currentTimeMillis() + 5000));
        sync.putFromFront();
        windows().get(0).onWindowFocusChanged(true);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(600));
        assertEquals("copied here", pasted());
        assertTrue(windows().isEmpty());
        // Reading is not what the window is for: nothing went to the computer.
        assertEquals(0, computer.applied.size());
    }

    /** Some systems take nothing from a window over other apps, whatever has the focus. */
    @Test public void aPageHelpsWhereTheWindowDoesNot() throws Exception {
        org.robolectric.shadows.ShadowSettings.setCanDrawOverlays(true);
        while (shadowOf(app).getNextStartedActivity() != null) { }
        for (String text : new String[]{"first", "second", "third"}) {
            receiveInTheBackground(text);
            windows().get(0).onWindowFocusChanged(true);
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(2));
            assertTrue(text, windows().isEmpty());
            assertFalse(text, sync.cards().get(0).confirmed);
            Intent page = shadowOf(app).getNextStartedActivity();
            assertEquals(ClipCopyActivity.class.getName(), page.getComponent().getClassName());
            if (text.equals("second")) {
                // Copied on the computer before the page has done its work. It must not get lost.
                computer.engine.copiedText("third already", System.currentTimeMillis());
            }
            Clipboard.background = false;
            Clipboard.late = 3;
            var shown = Robolectric.buildActivity(ClipCopyActivity.class, page).setup();
            ClipCopyActivity window = shown.get();
            window.onWindowFocusChanged(true);
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(900));
            assertTrue(window.isFinishing());
            shown.destroy();
            if (text.equals("second")) {
                await("the next text", () -> "third already".equals(sync.cards().get(0).text));
                for (View view : new ArrayList<>(windows())) view.onWindowFocusChanged(true);
                shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(600));
                assertEquals("third already", pasted());
            } else assertEquals(text, pasted());
            assertTrue(sync.cards().get(0).confirmed);
            assertNull(received());
        }
        // Not over what was copied on the phone, and only once for each.
        receiveInTheBackground("last");
        windows().get(0).onWindowFocusChanged(true);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(2));
        Intent page = shadowOf(app).getNextStartedActivity();
        Clipboard.background = false;
        ClipData newer = ClipData.newPlainText("", "copied here");
        clipboard().setPrimaryClip(newer);
        org.robolectric.util.ReflectionHelpers.callInstanceMethod(newer.getDescription(), "setTimestamp",
                org.robolectric.util.ReflectionHelpers.ClassParameter.from(long.class, System.currentTimeMillis() + 5000));
        var shown = Robolectric.buildActivity(ClipCopyActivity.class, page).setup();
            ClipCopyActivity window = shown.get();
        window.onWindowFocusChanged(true);
        assertTrue(window.isFinishing());
        shown.destroy();
        assertEquals("copied here", pasted());
        sync.putFromFront();
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofSeconds(2));
        assertNull(shadowOf(app).getNextStartedActivity());
        assertEquals(0, computer.applied.size());
    }

    /** Tapping on one notice must not keep the next copy away. */
    @Test public void afterATapTheNextCopyStillArrives() throws Exception {
        for (String text : new String[]{"one", "two", "three"}) {
            receiveInTheBackground(text);
            Clipboard.background = false;
            Clipboard.late = 3;
            var shown = Robolectric.buildActivity(ClipCopyActivity.class, shadowOf(received().contentIntent).getSavedIntent()).setup();
            shown.get().onWindowFocusChanged(true);
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(900));
            assertEquals(text, pasted());
            shown.destroy();
            Thread.sleep(400); // Nobody copies faster on another device.
        }
    }

    /** The user stays in the chat: whatever is copied on the computer, and as often as it is, can be pasted there. */
    @Test public void picturesAndTextsCanBePastedOneAfterTheOther() throws Exception {
        org.robolectric.shadows.ShadowSettings.setCanDrawOverlays(true);
        List<Uri> pasted = new ArrayList<>();
        for (int i = 0; i < 3; i++) {
            sync.setFocused(false);
            Clipboard.background = true;
            byte[] picture = new byte[50_000];
            new Random(i).nextBytes(picture);
            boolean asFile = i == 2; // Copied in the Finder instead of taken as a screenshot.
            File source = new File(folder, "shot.png");
            Files.write(source.toPath(), picture);
            int cards = sync.cards().size(), descriptor = ParcelFileDescriptor.open(source, ParcelFileDescriptor.MODE_READ_ONLY).detachFd();
            if (asFile) computer.engine.copiedFiles(new int[]{descriptor}, new JSONObject().put("names", new JSONArray().put("shot.png")), null, System.currentTimeMillis());
            else computer.engine.copiedImage(descriptor, new JSONObject().put("mime", "image/png"), null, System.currentTimeMillis(), () -> { });
            await("picture " + i, () -> sync.cards().size() == cards + 1 && sync.cards().get(0).written);
            assertFalse(sync.cards().get(0).confirmed);
            Clipboard.background = false;
            Clipboard.late = 2;
            windows().get(0).onWindowFocusChanged(true);
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(600));
            assertTrue(sync.cards().get(0).confirmed && windows().isEmpty());
            ClipData clip = clipboard().getPrimaryClip();
            Uri uri = clip.getItemAt(0).getUri();
            assertTrue(clip.getDescription().hasMimeType("image/png"));
            try (InputStream input = app.getContentResolver().openInputStream(uri)) { assertArrayEquals(picture, input.readAllBytes()); }
            assertFalse(pasted.contains(uri));
            pasted.add(uri);
            assertTrue(String.valueOf(received().extras.getCharSequence(Notification.EXTRA_TEXT))
                    .contains(L10n.tr("可以直接粘贴；粘贴不了就点一下发送")));
            // A text in between.
            receiveInTheBackground("text " + i);
            Clipboard.background = false;
            windows().get(0).onWindowFocusChanged(true);
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(600));
            assertEquals("text " + i, pasted());
        }
        assertEquals(0, computer.applied.size());
    }

    private void receivePicture(int number) throws Exception {
        byte[] picture = new byte[50_000];
        new Random(number).nextBytes(picture);
        File source = new File(folder, "shot.png");
        Files.write(source.toPath(), picture);
        int cards = sync.cards().size();
        computer.engine.copiedImage(ParcelFileDescriptor.open(source, ParcelFileDescriptor.MODE_READ_ONLY).detachFd(),
                new JSONObject().put("mime", "image/png"), null, System.currentTimeMillis(), () -> { });
        await("picture " + number, () -> sync.cards().size() == cards + 1 && sync.cards().get(0).written);
    }
    private void pass(long time) throws Exception {
        java.util.function.LongSupplier before = ClipPictures.clock;
        ClipPictures.clock = () -> before.getAsLong() + time;
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(time));
        settle();
    }
    @Test public void picturesDoNotStayInTheGallery() throws Exception {
        Media.pictures.clear();
        Media.folder = folder;
        Robolectric.setupContentProvider(Media.class, "media");
        receivePicture(1);
        Uri first = clipboard().getPrimaryClip().getItemAt(0).getUri();
        assertEquals(java.util.Set.of(first.toString()), Media.pictures.keySet());
        // The notification can still pass it on when it is gone from there.
        Intent send = sync.shareIntent(sync.cards().get(0).id).getParcelableExtra(Intent.EXTRA_INTENT);
        assertEquals("cn.iyunci.yundesk.clips", ((Uri) send.getParcelableExtra(Intent.EXTRA_STREAM)).getAuthority());
        // Put there again, it is the same one.
        assertTrue(sync.copyAgain(sync.cards().get(0).id));
        assertEquals(1, Media.pictures.size());
        // It can be pasted for as long as it is on the clipboard.
        pass(ClipPictures.CLIPBOARD_MS / 2);
        assertEquals(1, Media.pictures.size());

        // The app in which it was pasted has some time to send it after something else is copied.
        copy(ClipData.newPlainText("label", "something else"));
        pass(ClipPictures.REPLACED_MS / 2);
        assertEquals(1, Media.pictures.size());
        pass(ClipPictures.REPLACED_MS);
        assertTrue(Media.pictures.isEmpty());

        // Wanted once more, it comes back. Nothing else is copied this time.
        assertTrue(sync.copyAgain(sync.cards().get(0).id));
        assertEquals(java.util.Set.of(clipboard().getPrimaryClip().getItemAt(0).getUri().toString()), Media.pictures.keySet());
        pass(ClipPictures.CLIPBOARD_MS + 1000);
        assertTrue(Media.pictures.isEmpty());

        // YunDesk was ended before it could do that.
        Uri left = new ClipPictures(app, Runnable::run).put(sync.cards().get(0).files.get(0), null);
        assertTrue(Media.pictures.containsKey(left.toString()));
        app.getSharedPreferences("clip_pictures", 0).edit().putLong(left.toString(), ClipPictures.clock.getAsLong() - 1).commit();
        new ClipPictures(app, Runnable::run);
        assertTrue(Media.pictures.isEmpty());
    }

    @Test public void selectedWordsArrive() throws Exception {
        Intent menu = new Intent(Intent.ACTION_PROCESS_TEXT).setType("text/plain");
        assertTrue(app.getPackageManager().queryIntentActivities(menu, 0).stream()
                .anyMatch(found -> found.activityInfo.name.endsWith(".ShareActivity")));
        ShareActivity window = Robolectric.buildActivity(ShareActivity.class,
                menu.putExtra(Intent.EXTRA_PROCESS_TEXT, "a few words").putExtra(Intent.EXTRA_PROCESS_TEXT_READONLY, true)).create().get();
        await("the words", () -> "a few words".equals(computer.text()));
        assertTrue(window.isFinishing());
    }

    private ClipSendActivity pressSend() {
        ClipSendActivity window = Robolectric.buildActivity(ClipSendActivity.class).setup().get();
        window.onWindowFocusChanged(true);
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(400));
        assertTrue(window.isFinishing());
        return window;
    }
    @Test public void theButtonSendsTheClipboard() throws Exception {
        clipboard().setPrimaryClip(ClipData.newPlainText("", "from the button"));
        pressSend();
        await("the clipboard", () -> "from the button".equals(computer.text()));
        // Asked for again, it goes out again.
        int before = computer.applied.size();
        pressSend();
        await("the same once more", () -> computer.applied.size() > before);
        // Not what is secret, and not what came from there.
        int after = computer.applied.size();
        ClipData secret = ClipData.newPlainText("", "a password");
        PersistableBundle extras = new PersistableBundle();
        extras.putBoolean("android.content.extra.IS_SENSITIVE", true);
        secret.getDescription().setExtras(extras);
        clipboard().setPrimaryClip(secret);
        pressSend();
        clipboard().setPrimaryClip(ClipSync.fromSession(ClipData.newPlainText("", "theirs")));
        pressSend();
        clipboard().clearPrimaryClip();
        pressSend();
        Thread.sleep(500);
        assertEquals(after, computer.applied.size());
    }

    @Test public void aSharedTextArrives() throws Exception {
        ShareActivity window = Robolectric.buildActivity(ShareActivity.class,
                new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, "https://example.org")).create().get();
        await("the text", () -> "https://example.org".equals(computer.text()));
        assertTrue(window.isFinishing());
    }

    @Test public void nothingPassesWhilePaused() throws Exception {
        sync.pause(ClipSync.HOUR);
        await("the end of the link", () -> !computer.linked);
        copy(ClipData.newPlainText("label", "during the pause"));
        sync.resume();
        await("the link", () -> computer.linked);
        copy(ClipData.newPlainText("label", "after it"));
        await("the text", () -> !computer.contents.isEmpty());
        assertEquals("after it", computer.text());
        assertEquals(1, computer.applied.size());
    }

    @Test public void saysWhenTheSystemKeepsItOffTheNetwork() throws Exception {
        String usual = sync.status();
        sync.clipEvent(ClipEngine.BLOCKED, new JSONObject().put("blocked", true), null);
        // Links that work are no reason to complain.
        assertEquals(usual, sync.status());
        sync.clipEvent(ClipEngine.DEVICES, new JSONObject().put("devices", new JSONArray()), null);
        assertEquals(L10n.tr("系统没有允许 YunDesk 访问局域网，请检查应用权限和 VPN"), sync.status());
        sync.clipEvent(ClipEngine.BLOCKED, new JSONObject().put("blocked", false), null);
        assertEquals(L10n.tr("没有已连接的设备"), sync.status());
    }

    @Test public void kindsCanBeSwitchedOff() throws Exception {
        sync.setOption("text", false);
        settle();
        copy(ClipData.newPlainText("label", "not this"));
        computer.engine.copiedText("nor that", System.currentTimeMillis());
        settle();
        assertEquals(0, computer.applied.size());
        assertTrue(sync.cards().isEmpty());
    }

    @Test public void theServiceStaysAndComesBack() throws Exception {
        service.get().onTaskRemoved(new Intent());
        assertFalse(shadowOf(service.get()).isStoppedBySelf());
        Notification running = shadowOf(service.get()).getLastForegroundNotification();
        assertEquals(ClipNotices.SERVICE, shadowOf(service.get()).getLastForegroundNotificationId());
        assertEquals(2, running.actions.length); // Send the clipboard, and pause.
        // After a restart of the phone, if it is still wanted.
        set(ClipSyncService.class, null, "running", false);
        while (shadowOf(app).getNextStartedService() != null) { }
        new ClipBootReceiver().onReceive(app, new Intent(Intent.ACTION_BOOT_COMPLETED));
        assertEquals(ClipSyncService.class.getName(), shadowOf(app).getNextStartedService().getComponent().getClassName());
        sync.setEnabled(false);
        while (shadowOf(app).getNextStartedService() != null) { }
        new ClipBootReceiver().onReceive(app, new Intent(Intent.ACTION_BOOT_COMPLETED));
        assertNull(shadowOf(app).getNextStartedService());
        await("the end of the link", () -> !computer.linked);
    }

    /** Android ends a stopped service later, when the next one may be wanted already. */
    @Test public void offAndOnAgainAtOnce() throws Exception {
        while (shadowOf(app).getNextStartedService() != null) { }
        sync.setEnabled(false);
        sync.setEnabled(true);
        Intent again = shadowOf(app).getNextStartedService();
        assertNotNull("The service must be started again", again);
        service.destroy();
        service = Robolectric.buildService(ClipSyncService.class).create();
        service.get().onStartCommand(again, 0, 1);
        assertTrue(sync.running());
        tellPhone();
        await("the link", () -> computer.linked && sync.linked() == 1);
    }

    @Test public void withdrawingConsentEndsIt() throws Exception {
        app.getSharedPreferences("settings", 0).edit().putBoolean("networkConsent", false).commit();
        sync.apply();
        assertFalse(sync.running());
        await("the end of the link", () -> !computer.linked);
    }

    @Test public void theProviderOpensOnlyReceivedFiles() throws Exception {
        ClipProvider provider = Robolectric.setupContentProvider(ClipProvider.class, app.getPackageName() + ".clips");
        File secret = new File(app.getCacheDir(), "secret.txt"), good = new File(ClipFiles.outbox(app), "id/a b#c.txt");
        good.getParentFile().mkdirs();
        Files.write(good.toPath(), new byte[]{1});
        Files.write(secret.toPath(), new byte[]{2});
        provider.openFile(ClipProvider.uri(app, good), "r").close();
        String base = "content://" + app.getPackageName() + ".clips/";
        for (String bad : new String[]{"outbox/../../secret.txt", "outbox/%2e%2e/%2e%2e/secret.txt", "../secret.txt", "outbox/id", "sending/x", ""})
            assertThrows(bad, FileNotFoundException.class, () -> provider.openFile(Uri.parse(base + bad), "r"));
        assertThrows(FileNotFoundException.class, () -> provider.openFile(ClipProvider.uri(app, good), "rw"));
    }
}
