/* SPDX-License-Identifier: LGPL-2.1-or-later */
package org.hunmin.ime;

/** The JNI surface the host tier-C trace emitter needs.
 *
 * The binary class name and the static native method names are the contract
 * frontends/android/app/src/main/cpp/hunmin-jni.c exports
 * (Java_org_hunmin_ime_HunminNativeBridge_*), so this Java class loads the same
 * host shim without the Android/Kotlin unit-test source set. */
public final class HunminNativeBridge {
    private HunminNativeBridge() {}

    public static native long nativeCtxNew(String dataDir);
    public static native void nativeCtxFree(long ctx);
    public static native int nativeLayoutCount(long ctx);
    public static native String nativeLayoutId(long ctx, int i);
    public static native boolean nativeLayoutSupported(long ctx, int i);
    public static native long nativeIcNew(long ctx, String layout);
    public static native void nativeIcFree(long ic);
    public static native boolean nativeProcess(long ic, int ch);
    public static native String nativeCommit(long ic);
    public static native String nativePreedit(long ic);
    public static native String nativeFlush(long ic);

    // Shared buffered layer (the same surface HunminAdapter uses in Kotlin).
    public static native long nativeLayerNew(long ctx, String hangul, String latin, String behavior);
    public static native int nativeLayerClassify(long layer, int base, int shift, int mods, int id,
                                                 boolean candidatesOpen, boolean languageKey);
    public static native void nativeLayerFree(long layer);
    public static native boolean nativeLayerKey(long layer, int base, int shift);
    public static native String nativeLayerDelivered(long layer);
    public static native String nativeLayerDisplay(long layer);
    public static native String nativeLayerCommitWord(long layer);
    public static native boolean nativeLayerSetOption(long layer, String name, int value);
}
