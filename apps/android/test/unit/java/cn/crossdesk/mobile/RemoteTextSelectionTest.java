package cn.crossdesk.mobile;

import org.junit.Test;

import static org.junit.Assert.*;

public class RemoteTextSelectionTest {
    private final RemoteTextSelection selection = new RemoteTextSelection();

    private void drag(boolean selecting) {
        selection.pointer(1, 10, 10, selecting, 1000);
        selection.pointer(2, 80, 10, selecting, 1500);
    }
    private void click(long at) {
        selection.pointer(1, 10, 10, false, at);
        selection.pointer(2, 10, 10, false, at + 10);
    }

    @Test public void dragOverTextSelects() {
        selection.cursor(7, 0);
        selection.pointer(1, 10, 10, false, 1000);
        assertTrue(selection.active());
        assertFalse(selection.selected());
        selection.pointer(2, 80, 10, false, 1500);
        assertTrue(selection.selected());
        selection.pointer(0, 200, 200, false, 2000); // Moving the pointer keeps the selection.
        assertTrue(selection.selected());
        selection.pointer(1, 200, 200, false, 2500);
        assertFalse(selection.selected());
    }
    @Test public void dragOfAWindowDoesNotSelect() {
        drag(false);
        assertFalse(selection.selected());
        assertFalse(selection.active());
    }
    @Test public void selectModeNeedsNoTextCursor() {
        drag(true);
        assertTrue(selection.selected());
    }
    @Test public void staleTextCursorDoesNotCount() {
        selection.cursor(7, 0);
        selection.pointer(1, 10, 10, false, 1000);
        selection.cursor(0, 1080);
        selection.pointer(2, 80, 10, false, 1500);
        assertFalse(selection.selected());
    }
    @Test public void dragMayEndOutsideTheText() {
        selection.cursor(7, 0);
        selection.pointer(1, 10, 10, false, 1000);
        selection.cursor(0, 1400);
        selection.pointer(2, 80, 10, false, 1500);
        assertTrue(selection.selected());
    }
    @Test public void cursorMayArriveShortlyAfterTheDrag() {
        drag(false);
        selection.cursor(7, 1700);
        assertTrue(selection.selected());
        selection.reset();
        selection.cursor(0, 1800);
        drag(false);
        selection.cursor(7, 2000);
        assertFalse(selection.selected());
    }
    @Test public void onlyADoubleClickSelects() {
        selection.cursor(7, 0);
        click(1000);
        assertFalse(selection.selected());
        click(1250);
        assertTrue(selection.selected());
        click(3000);
        assertFalse(selection.selected());
    }
    @Test public void resetDuringAPressSelectsNothing() {
        selection.cursor(7, 0);
        selection.pointer(1, 10, 10, false, 1000);
        selection.reset();
        selection.pointer(2, 80, 10, false, 1500);
        assertFalse(selection.selected());
    }
}
