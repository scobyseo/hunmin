/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * TraceEmit — tier C trace emitter for the Android frontend.
 *
 * Java port of the former Kotlin unit-test emitter (issue #410): the emitter
 * only needs the JNI shim (HunminNativeBridge) and Java stdlib, so javac in
 * the JDK compiles it without Gradle, the Kotlin compiler, the Android SDK or
 * the unit-test source set. tools/android-trace-emit.sh compiles these two
 * files and runs this class directly.
 */
package org.hunmin.ime;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

public final class TraceEmit {
    private TraceEmit() {}

    public static void main(String[] args) throws IOException {
        if (args.length < 1) {
            System.err.println("usage: TraceEmit <trace.in>");
            System.exit(2);
        }
        File traceFile = new File(args[0]);
        if (!traceFile.exists()) {
            System.err.println("trace-emit: cannot open " + traceFile);
            System.exit(2);
        }

        String shimPath = System.getenv("HUNMIN_JNI_LIB");
        if (shimPath == null) {
            System.err.println("skip: HUNMIN_JNI_LIB not set");
            System.exit(77);
        }
        String repoRoot = System.getenv("HUNMIN_REPO_ROOT");
        if (repoRoot == null) {
            System.err.println("skip: HUNMIN_REPO_ROOT not set");
            System.exit(77);
        }
        File shimFile = new File(shimPath);
        if (!shimFile.exists()) {
            System.err.println("skip: host JNI shim not found at " + shimPath
                    + " (run tools/build-host-jni.sh)");
            System.exit(77);
        }
        System.load(shimFile.getAbsolutePath());

        File dataDir = new File(repoRoot, "libhunmin/data");
        if (!dataDir.isDirectory()) {
            System.err.println("trace-emit: libhunmin data not found at " + dataDir);
            System.exit(2);
        }

        List<String> lines = new ArrayList<>();
        for (String line : Files.readAllLines(traceFile.toPath(), StandardCharsets.UTF_8)) {
            if (!line.isBlank()) {
                lines.add(line);
            }
        }
        if (lines.isEmpty() || !lines.get(0).contains("\"meta\"")) {
            System.err.println("trace-emit: line 1 must be meta (docs/trace-spec.md)");
            System.exit(2);
        }

        @SuppressWarnings("unchecked")
        Map<String, Object> meta = (Map<String, Object>) parseJson(lines.get(0));
        @SuppressWarnings("unchecked")
        Map<String, Object> metaObj = (Map<String, Object>) meta.get("meta");
        if (metaObj == null) {
            System.err.println("trace-emit: meta object missing");
            System.exit(2);
        }
        Object layoutObj = metaObj.get("layout");
        if (!(layoutObj instanceof String)) {
            System.err.println("trace-emit: meta.layout missing");
            System.exit(2);
        }
        String layout = (String) layoutObj;
        Object platformObj = metaObj.get("platform");
        if (!(platformObj instanceof String)) {
            System.err.println("trace-emit: meta.platform missing");
            System.exit(2);
        }
        String platform = (String) platformObj;
        if (!platform.equals("android")) {
            System.err.println("trace-emit: platform '" + platform
                    + "' not supported by this runner");
            System.exit(2);
        }

        long ctx = HunminNativeBridge.nativeCtxNew(dataDir.getAbsolutePath());
        if (ctx == 0L) {
            System.err.println("trace-emit: hunmin_ctx_new found no layout in "
                    + dataDir.getAbsolutePath());
            System.exit(2);
        }
        int n = HunminNativeBridge.nativeLayoutCount(ctx);
        boolean layoutSupported = false;
        for (int i = 0; i < n; i++) {
            if (HunminNativeBridge.nativeLayoutSupported(ctx, i)
                    && HunminNativeBridge.nativeLayoutId(ctx, i).equals(layout)) {
                layoutSupported = true;
                break;
            }
        }
        if (!layoutSupported) {
            System.err.println("trace-emit: layout '" + layout + "' not supported");
            System.exit(2);
        }

        long ic = HunminNativeBridge.nativeIcNew(ctx, layout);
        if (ic == 0L) {
            System.err.println("trace-emit: hunmin_ic_new failed for layout '" + layout + "'");
            System.exit(2);
        }

        System.out.println(lines.get(0));

        List<String> expectedCommits = new ArrayList<>();
        for (int i = 1; i < lines.size(); i++) {
            String line = lines.get(i);
            if (line.contains("\"meta\"")) {
                continue;
            }
            Map<String, Object> rec = parseJson(line);
            Object commit = rec.get("commit");
            expectedCommits.add(commit instanceof String ? (String) commit : "");
        }

        int emitted = 0;
        String previousPreedit = "";
        for (int i = 1; i < lines.size(); i++) {
            String line = lines.get(i);
            if (line.contains("\"meta\"")) {
                HunminNativeBridge.nativeIcFree(ic);
                ic = HunminNativeBridge.nativeIcNew(ctx, layout);
                if (ic == 0L) {
                    System.err.println("trace-emit: hunmin_ic_new failed at a case separator");
                    System.exit(2);
                }
                previousPreedit = "";
                System.out.println(line);
                continue;
            }
            Map<String, Object> rec = parseJson(line);
            Object inObjRaw = rec.get("in");
            if (!(inObjRaw instanceof Map)) {
                continue;
            }
            @SuppressWarnings("unchecked")
            Map<String, Object> inObj = (Map<String, Object>) inObjRaw;
            int keyCode = inObj.get("keycode") instanceof Number
                    ? ((Number) inObj.get("keycode")).intValue() : 0;
            int mods = inObj.get("mods") instanceof Number
                    ? ((Number) inObj.get("mods")).intValue() : 0;
            boolean used = HunminNativeBridge.nativeProcess(ic, keyCode);
            String actualCommit;
            if (used) {
                actualCommit = HunminNativeBridge.nativeCommit(ic);
            } else {
                actualCommit = HunminNativeBridge.nativeFlush(ic);
            }
            if (actualCommit == null) {
                actualCommit = "";
            }
            String preedit = HunminNativeBridge.nativePreedit(ic);
            if (preedit == null) {
                preedit = "";
            }
            String expected = emitted < expectedCommits.size()
                    ? expectedCommits.get(emitted) : "";
            emitted++;
            if (!actualCommit.equals(expected)) {
                System.err.println("trace-emit: commit mismatch at event " + emitted);
                System.err.println("  expected: " + expected);
                System.err.println("  got:      " + actualCommit);
                System.exit(1);
            }
            Map<String, Object> inEcho = new LinkedHashMap<>();
            inEcho.put("keycode", (long) keyCode);
            inEcho.put("mods", (long) mods);
            Map<String, Object> out = new LinkedHashMap<>();
            out.put("in", inEcho);
            out.put("commit", expected);
            out.put("preedit", preedit);
            out.put("consumed", used);
            System.out.println(jsonEncode(out));
            previousPreedit = preedit;
        }

        if (!previousPreedit.isEmpty()) {
            String tail = HunminNativeBridge.nativeFlush(ic);
            if (tail == null) {
                tail = "";
            }
        }
        HunminNativeBridge.nativeIcFree(ic);
        HunminNativeBridge.nativeCtxFree(ctx);
    }

    /** Minimal JSON parser for the exact trace format. */
    @SuppressWarnings("unchecked")
    private static Map<String, Object> parseJson(String line) {
        return (Map<String, Object>) parseJsonValue(line);
    }

    private static Object parseJsonValue(String s) {
        String trimmed = s.trim();
        if (trimmed.startsWith("{")) {
            return parseJsonObject(trimmed);
        } else if (trimmed.startsWith("[")) {
            return parseJsonArray(trimmed);
        } else if (trimmed.startsWith("\"")) {
            return parseJsonString(trimmed);
        } else if (trimmed.equals("true") || trimmed.equals("false")) {
            return Boolean.parseBoolean(trimmed);
        } else if (trimmed.equals("null")) {
            return null;
        } else {
            try {
                return Long.parseLong(trimmed);
            } catch (NumberFormatException e) {
                try {
                    return Double.parseDouble(trimmed);
                } catch (NumberFormatException e2) {
                    return trimmed;
                }
            }
        }
    }

    private static Map<String, Object> parseJsonObject(String s) {
        String content = s.substring(1, s.length() - 1).trim();
        Map<String, Object> map = new LinkedHashMap<>();
        int i = 0;
        while (i < content.length()) {
            while (i < content.length() && Character.isWhitespace(content.charAt(i))) i++;
            if (i >= content.length()) break;

            if (content.charAt(i) != '"') {
                throw new IllegalArgumentException("Expected '\"' at " + i + " in " + content);
            }
            i++;
            int keyStart = i;
            while (i < content.length() && content.charAt(i) != '"') {
                if (content.charAt(i) == '\\' && i + 1 < content.length()) i += 2; else i++;
            }
            String key = content.substring(keyStart, i);
            i++;

            while (i < content.length() && Character.isWhitespace(content.charAt(i))) i++;
            if (i >= content.length() || content.charAt(i) != ':') {
                throw new IllegalArgumentException("Expected ':' at " + i + " in " + content);
            }
            i++;
            while (i < content.length() && Character.isWhitespace(content.charAt(i))) i++;

            int valueStart = i;
            int depth = 0;
            boolean inString = false;
            boolean escaped = false;
            while (i < content.length()) {
                char c = content.charAt(i);
                if (!escaped && c == '"') {
                    inString = !inString;
                } else if (!escaped && c == '\\') {
                    escaped = true;
                    i++;
                    continue;
                } else if (!inString && (c == '{' || c == '[')) {
                    depth++;
                } else if (!inString && (c == '}' || c == ']')) {
                    depth--;
                } else if (!inString && depth == 0 && c == ',') {
                    break;
                }
                escaped = false;
                i++;
            }
            String valueStr = content.substring(valueStart, i).trim();
            map.put(key, parseJsonValue(valueStr));

            while (i < content.length() && Character.isWhitespace(content.charAt(i))) i++;
            if (i < content.length() && content.charAt(i) == ',') i++;
        }
        return map;
    }

    private static List<Object> parseJsonArray(String s) {
        return new ArrayList<>();
    }

    private static String parseJsonString(String s) {
        String content = s.substring(1, s.length() - 1);
        StringBuilder sb = new StringBuilder();
        int i = 0;
        while (i < content.length()) {
            char c = content.charAt(i);
            if (c == '\\' && i + 1 < content.length()) {
                char next = content.charAt(i + 1);
                switch (next) {
                    case '"': sb.append('"'); break;
                    case '\\': sb.append('\\'); break;
                    case 'n': sb.append('\n'); break;
                    case 'r': sb.append('\r'); break;
                    case 't': sb.append('\t'); break;
                    case 'u': {
                        if (i + 5 < content.length()) {
                            String hex = content.substring(i + 2, i + 6);
                            sb.append((char) Integer.parseInt(hex, 16));
                            i += 5;
                        } else {
                            sb.append(next);
                        }
                        break;
                    }
                    default: sb.append(next); break;
                }
                i += 2;
            } else {
                sb.append(c);
                i++;
            }
        }
        return sb.toString();
    }

    private static String jsonEncode(Map<String, Object> map) {
        StringBuilder sb = new StringBuilder();
        sb.append('{');
        boolean first = true;
        for (Map.Entry<String, Object> e : map.entrySet()) {
            if (!first) sb.append(',');
            first = false;
            sb.append('"').append(e.getKey()).append("\":");
            jsonEncodeValue(sb, e.getValue());
        }
        sb.append('}');
        return sb.toString();
    }

    private static void jsonEncodeValue(StringBuilder sb, Object value) {
        if (value instanceof String) {
            sb.append('"');
            for (char c : ((String) value).toCharArray()) {
                switch (c) {
                    case '"': sb.append("\\\""); break;
                    case '\\': sb.append("\\\\"); break;
                    case '\n': sb.append("\\n"); break;
                    case '\r': sb.append("\\r"); break;
                    case '\t': sb.append("\\t"); break;
                    default:
                        if (c < ' ') {
                            sb.append(String.format("\\u%04x", (int) c));
                        } else {
                            sb.append(c);
                        }
                        break;
                }
            }
            sb.append('"');
        } else if (value instanceof Boolean || value instanceof Number) {
            sb.append(value);
        } else if (value instanceof Map) {
            sb.append('{');
            boolean first = true;
            for (Map.Entry<?, ?> e : ((Map<?, ?>) value).entrySet()) {
                if (!first) sb.append(',');
                first = false;
                sb.append('"').append(e.getKey()).append("\":");
                jsonEncodeValue(sb, e.getValue());
            }
            sb.append('}');
        } else {
            sb.append("null");
        }
    }
}
