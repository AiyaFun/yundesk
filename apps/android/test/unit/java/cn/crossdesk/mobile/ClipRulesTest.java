package cn.crossdesk.mobile;

import static org.junit.Assert.*;

import java.util.List;
import org.junit.Test;

public class ClipRulesTest {
    @Test public void tellsTextsPicturesAndFilesApart() {
        List<String> none = List.of(), picture = List.of("image/png"), video = List.of("video/mp4");
        assertEquals(ClipRules.Kind.TEXT, ClipRules.kind("hello", none, true, false));
        assertEquals(ClipRules.Kind.NOTHING, ClipRules.kind("", none, true, false));
        assertEquals(ClipRules.Kind.NOTHING, ClipRules.kind(null, none, false, false));
        assertEquals(ClipRules.Kind.IMAGE, ClipRules.kind(null, picture, false, true));
        assertEquals(ClipRules.Kind.FILES, ClipRules.kind(null, video, false, false));
        assertEquals(ClipRules.Kind.FILES, ClipRules.kind(null, List.of("image/png", "image/png"), false, true));
        // Chat apps describe a picture in words. Editors put a document next to a real text.
        assertEquals(ClipRules.Kind.IMAGE, ClipRules.kind("[图片]", picture, true, false));
        assertEquals(ClipRules.Kind.TEXT, ClipRules.kind("a paragraph", picture, true, false));
        assertEquals(ClipRules.Kind.IMAGE, ClipRules.kind("caption", picture, true, true));
    }

    @Test public void namesFilesSoThatOtherSystemsUnderstand() {
        assertEquals("video.mp4", ClipRules.fileName("video.mp4", "mp4"));
        assertEquals("1000012345.jpg", ClipRules.fileName("1000012345", "jpg"));
        assertEquals("v1.2 notes.pdf", ClipRules.fileName("v1.2 notes", "pdf"));
        assertEquals("file", ClipRules.fileName(null, null));
        assertEquals(".._.._etc_passwd", ClipRules.fileName("../../etc/passwd", ""));
        assertEquals("报告.docx", ClipRules.fileName(" 报告.docx ", "docx"));
    }

    @Test public void showsSizesAndLengths() {
        assertEquals("0 B", ClipRules.size(0));
        assertEquals("1.5 KB", ClipRules.size(1536));
        assertEquals("25 MB", ClipRules.size(25L << 20));
        assertEquals("10 GB", ClipRules.size(10L << 30));
        assertEquals("0:07", ClipRules.duration(7_400));
        assertEquals("1:01:05", ClipRules.duration(3_665_000));
    }

    @Test public void registersOnlyWhenTheListLacksThisPhoneTwice() {
        ClipRules.Registration entry = new ClipRules.Registration();
        assertFalse(entry.due(true, false, 0));
        assertTrue(entry.waiting());
        assertTrue(entry.due(true, false, 25_000));
        // The service may be slow, or drop it. It is not asked again and again.
        assertFalse(entry.due(true, false, 50_000));
        assertFalse(entry.due(true, false, 300_000));
        assertTrue(entry.due(true, false, 325_000));
        assertFalse(entry.due(true, true, 350_000));
        assertFalse(entry.waiting());
        // Missing once may only be a report that has not arrived.
        assertFalse(entry.due(true, false, 1_000_000));
        assertFalse(entry.due(true, true, 1_025_000));
        assertFalse(entry.due(true, false, 1_050_000));
        // Switched off.
        assertFalse(entry.due(false, false, 2_000_000));
        assertFalse(entry.waiting());
    }
}
