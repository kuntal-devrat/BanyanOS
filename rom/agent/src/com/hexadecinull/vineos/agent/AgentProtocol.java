package com.hexadecinull.vineos.agent;

import java.io.ByteArrayOutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.regex.Pattern;

/** Parsing and escaping for the agent line protocol, apart from VineAgent so a plain JVM can test it, and strict because lines come from outside. */
public final class AgentProtocol {
    /** Android supports 10 simultaneous pointers. */
    public static final int MAX_POINTERS = 10;
    /** Longest request line accepted. Longer lines close the session. */
    public static final int MAX_LINE_BYTES = 256 * 1024;
    private static final Pattern PACKAGE = Pattern.compile("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z0-9_]+)+");

    private AgentProtocol() {}

    /** A request line split into its name and the rest of the line. */
    public static final class Command {
        public final String name;
        public final String rest;

        Command(String name, String rest) {
            this.name = name;
            this.rest = rest;
        }

        public String[] words() {
            return rest.isEmpty() ? new String[0] : rest.split(" ");
        }
    }

    /** One touch event: the action, which finger it concerns and the position of every finger (0 to 1). */
    public static final class Touch {
        public final int action;
        public final int actionIndex;
        public final int[] ids;
        public final float[] x;
        public final float[] y;

        Touch(int action, int actionIndex, int[] ids, float[] x, float[] y) {
            this.action = action;
            this.actionIndex = actionIndex;
            this.ids = ids;
            this.x = x;
            this.y = y;
        }
    }

    /** A command to run in the guest: how long it may take and its arguments, which are never passed through a shell. */
    public static final class Exec {
        public final long timeoutMs;
        public final List<String> argv;

        Exec(long timeoutMs, List<String> argv) {
            this.timeoutMs = timeoutMs;
            this.argv = argv;
        }
    }

    public static final int MAX_EXEC_ARGS = 64;
    public static final int MAX_EXEC_ARG_CHARS = 4096;
    public static final long MIN_EXEC_MS = 100;
    public static final long MAX_EXEC_MS = 120000;

    /** Splits "name rest". Returns null for an empty line. */
    public static Command parse(String line) {
        if (line == null) return null;
        final String t = line.trim();
        if (t.isEmpty()) return null;
        final int sp = t.indexOf(' ');
        return sp < 0 ? new Command(t, "") : new Command(t.substring(0, sp), t.substring(sp + 1));
    }

    /** Parses "action index count id x y ...". Returns null for malformed or out of range input. */
    public static Touch parseTouch(String rest) {
        final String[] w = rest.isEmpty() ? new String[0] : rest.split(" ");
        if (w.length < 3) return null;
        final Integer action = intOrNull(w[0]);
        final Integer index = intOrNull(w[1]);
        final Integer n = intOrNull(w[2]);
        if (action == null || index == null || n == null) return null;
        if (n < 1 || n > MAX_POINTERS || w.length != 3 + n * 3) return null;
        if (index < 0 || index >= n) return null;
        final int[] ids = new int[n];
        final float[] xs = new float[n];
        final float[] ys = new float[n];
        for (int i = 0; i < n; i++) {
            final Integer id = intOrNull(w[3 + i * 3]);
            final Float x = floatOrNull(w[4 + i * 3]);
            final Float y = floatOrNull(w[5 + i * 3]);
            if (id == null || x == null || y == null) return null;
            ids[i] = id;
            xs[i] = clamp01(x);
            ys[i] = clamp01(y);
        }
        return new Touch(action, index, ids, xs, ys);
    }

    /** Parses "timeout_ms arg<TAB>arg..." with a clamped timeout, null for no command or too many or too long arguments. */
    public static Exec parseExec(String rest) {
        if (rest == null) return null;
        final int sp = rest.indexOf(' ');
        if (sp <= 0 || sp == rest.length() - 1) return null;
        final Integer timeout = intOrNull(rest.substring(0, sp));
        if (timeout == null) return null;
        final String[] raw = rest.substring(sp + 1).split("\t", -1);
        if (raw.length > MAX_EXEC_ARGS) return null;
        final List<String> argv = new ArrayList<String>();
        for (String r : raw) {
            final String arg = unescape(r);
            if (arg.length() > MAX_EXEC_ARG_CHARS) return null;
            argv.add(arg);
        }
        if (argv.get(0).isEmpty()) return null;
        return new Exec(Math.max(MIN_EXEC_MS, Math.min(MAX_EXEC_MS, (long) timeout)), argv);
    }

    /** Maps the phone's finger ids to the small pointer slots Android wants, and frees a slot when its finger lifts. */
    public static final class PointerTracker {
        private final int[] hostIds = new int[MAX_POINTERS];
        private final boolean[] used = new boolean[MAX_POINTERS];

        public int[] map(int[] ids) {
            final int[] out = new int[ids.length];
            for (int i = 0; i < ids.length; i++) out[i] = slotFor(ids[i]);
            return out;
        }

        public void release(int hostId) {
            for (int s = 0; s < MAX_POINTERS; s++) {
                if (used[s] && hostIds[s] == hostId) used[s] = false;
            }
        }

        public void clear() {
            Arrays.fill(used, false);
        }

        private int slotFor(int hostId) {
            for (int s = 0; s < MAX_POINTERS; s++) {
                if (used[s] && hostIds[s] == hostId) return s;
            }
            for (int s = 0; s < MAX_POINTERS; s++) {
                if (!used[s]) {
                    used[s] = true;
                    hostIds[s] = hostId;
                    return s;
                }
            }
            used[MAX_POINTERS - 1] = true;
            hostIds[MAX_POINTERS - 1] = hostId;
            return MAX_POINTERS - 1;
        }
    }

    public static boolean validKeycode(int code) {
        return code > 0 && code < 1000;
    }

    /** Same rule as the phone side (HelperProtocol.isValidPackageName), so a package name cannot carry shell syntax into a command. */
    public static boolean validPackage(String name) {
        return name != null && name.length() <= 255 && PACKAGE.matcher(name).matches();
    }

    /** Reverses escape. */
    public static String unescape(String s) {
        if (s.indexOf('\\') < 0) return s;
        final StringBuilder out = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            final char c = s.charAt(i);
            if (c == '\\' && i + 1 < s.length()) {
                final char n = s.charAt(++i);
                out.append(n == 'n' ? '\n' : n == 'r' ? '\r' : n == 't' ? '\t' : n);
            } else {
                out.append(c);
            }
        }
        return out.toString();
    }

    /** Escapes backslash, tab and newline so a value fits on one line. */
    public static String escape(String s) {
        final StringBuilder out = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            final char c = s.charAt(i);
            out.append(c == '\n' ? "\\n" : c == '\r' ? "\\r" : c == '\t' ? "\\t" : c == '\\' ? "\\\\" : String.valueOf(c));
        }
        return out.toString();
    }

    public static String payloadLine(String s) {
        final String t = s.replace('\r', ' ').replace('\n', ' ');
        return t.equals(".") ? ".." : t;
    }

    /** Replaces line breaks and tabs in an app label with spaces, so it fits on one protocol line. */
    public static String cleanLabel(String s) {
        return s.replace('\r', ' ').replace('\n', ' ').replace('\t', ' ').trim();
    }

    public static String ok(String head, List<String> lines) {
        final StringBuilder sb = new StringBuilder("ok");
        if (head != null && !head.isEmpty()) sb.append(' ').append(payloadLine(head));
        sb.append('\n');
        for (String l : lines) sb.append(payloadLine(l)).append('\n');
        return sb.append(".\n").toString();
    }

    public static String ok(String head) {
        return ok(head, new ArrayList<String>());
    }

    public static String err(String message) {
        return "err " + payloadLine(message == null || message.isEmpty() ? "failed" : message) + "\n.\n";
    }

    public static String appsReply(List<String[]> apps) {
        final List<String[]> sorted = new ArrayList<String[]>(apps);
        java.util.Collections.sort(sorted, new java.util.Comparator<String[]>() {
            @Override
            public int compare(String[] a, String[] b) {
                final int c = a[1].compareToIgnoreCase(b[1]);
                return c != 0 ? c : a[0].compareTo(b[0]);
            }
        });
        final List<String> lines = new ArrayList<String>();
        for (String[] a : sorted) lines.add(a[0] + "\t" + cleanLabel(a[1]));
        return ok(String.valueOf(lines.size()), lines);
    }

    public static final class LineSplitter {
        private final ByteArrayOutputStream cur = new ByteArrayOutputStream();
        private boolean overflow;

        public List<String> feed(byte[] buf, int len) {
            final List<String> lines = new ArrayList<String>();
            for (int i = 0; i < len; i++) {
                final byte b = buf[i];
                if (b == '\n') {
                    if (!overflow) lines.add(new String(cur.toByteArray(), java.nio.charset.StandardCharsets.UTF_8));
                    cur.reset();
                    overflow = false;
                } else if (!overflow) {
                    if (cur.size() >= MAX_LINE_BYTES) {
                        overflow = true;
                        cur.reset();
                    } else {
                        cur.write(b);
                    }
                }
            }
            return lines;
        }
    }

    private static float clamp01(float v) {
        return v < 0f ? 0f : (v > 1f ? 1f : v);
    }

    private static Integer intOrNull(String s) {
        try {
            return Integer.valueOf(s);
        } catch (NumberFormatException e) {
            return null;
        }
    }

    private static Float floatOrNull(String s) {
        try {
            final float f = Float.parseFloat(s);
            return Float.isNaN(f) || Float.isInfinite(f) ? null : Float.valueOf(f);
        } catch (NumberFormatException e) {
            return null;
        }
    }
}
