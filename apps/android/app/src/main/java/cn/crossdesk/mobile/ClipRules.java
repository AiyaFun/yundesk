package cn.crossdesk.mobile;

import java.util.List;
import java.util.Locale;

/** Decisions of clipboard sync that need no Android, so that they can be tested on any computer. */
final class ClipRules {
    enum Kind { NOTHING, TEXT, IMAGE, FILES }
    /** What a clip is about. Chat apps put a word such as "[图片]" next to a copied picture. */
    static Kind kind(CharSequence text, List<String> documentTypes, boolean declaresText, boolean declaresImage) {
        boolean placeholder = text == null || isPlaceholder(text.toString());
        if (documentTypes.isEmpty()) return text == null || text.length() == 0 ? Kind.NOTHING : Kind.TEXT;
        if (!placeholder && declaresText && !declaresImage) return Kind.TEXT;
        return documentTypes.size() == 1 && documentTypes.get(0).startsWith("image/") ? Kind.IMAGE : Kind.FILES;
    }
    static boolean isPlaceholder(String text) {
        String t = text.replace("\uFFFC", "").trim();
        return t.isEmpty() || "[图片]".equals(t) || "[Image]".equalsIgnoreCase(t)
                || "[图片消息]".equals(t) || "[动画表情]".equals(t) || "[表情]".equals(t)
                || "[Sticker]".equalsIgnoreCase(t) || "[Photo]".equalsIgnoreCase(t) || "[截图]".equals(t);
    }

    /** A document's name as another app gives it, with an ending that other systems understand. */
    static String fileName(String name, String extension) {
        String result = name == null ? "" : name.replace('/', '_').replace('\\', '_').trim();
        if (result.isEmpty()) result = "file";
        int dot = result.lastIndexOf('.');
        boolean ends = dot > 0 && dot < result.length() - 1 && result.length() - dot <= 10
                && result.substring(dot + 1).matches("[A-Za-z0-9]+");
        return ends || extension == null || extension.isEmpty() ? result : result + "." + extension;
    }

    static String size(long bytes) {
        if (bytes < 1024) return bytes + " B";
        double value = bytes;
        String[] units = {"KB", "MB", "GB", "TB"};
        int unit = -1;
        do { value /= 1024; ++unit; } while (value >= 1000 && unit < units.length - 1);
        return String.format(Locale.ROOT, value < 10 ? "%.1f %s" : "%.0f %s", value, units[unit]);
    }
    static String duration(long ms) {
        long seconds = Math.round(ms / 1000.0);
        return seconds >= 3600
                ? String.format(Locale.ROOT, "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60)
                : String.format(Locale.ROOT, "%d:%02d", seconds / 60, seconds % 60);
    }

    /**
     * Whether this phone must add itself to the account's list, by the same rule as the desktop:
     * the usual report may carry the key already, so a second list has to miss it as well, and it
     * is not tried more than once in five minutes.
     */
    static final class Registration {
        private static final long PAUSE_MS = 5 * 60 * 1000;
        private int missing;
        private long next;
        boolean due(boolean wanted, boolean listed, long now) {
            missing = !wanted || listed ? 0 : missing + 1;
            if (missing < 2 || now < next) return false;
            next = now + PAUSE_MS;
            return true;
        }
        boolean waiting() { return missing > 0; }
        void reset() { missing = 0; next = 0; }
    }
    private ClipRules() {}
}
