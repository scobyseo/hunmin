/*
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * hunmin-jni.c — the JNI bridge between the Kotlin frontend and libhunmin.
 *
 * This file is the *whole* native surface of the Android frontend, and it is
 * deliberately mechanical: one function per libhunmin entry point the adapter
 * actually uses, no decisions, no policy, no layout knowledge. Everything it
 * exists to do is handle conversion and UTF-8 marshalling. That is the same
 * thin-adapter rule the fcitx5 addon follows (PLAN.md rule #4), and it holds
 * here for a stronger reason: a JNI function that makes a decision is a
 * decision no tier can test, because tier E1 mocks InputConnection, not JNI.
 *
 * Deliberately NOT here:
 *   - key mapping. That belongs to HunminAdapter, in Kotlin, where tier E1 can
 *     assert it without a device.
 *   - data path resolution. See HunminDataInstaller.install().
 *   - anything that caches. libhunmin's own return-value lifetime rule (valid
 *     until the next call on that ic) is honoured here rather than papered over
 *     with a Kotlin-side buffer, because a buffer would be a second copy of
 *     that rule and could disagree with it.
 *
 * See docs/DESIGN-FRONTEND.md Part B for the per-function assumptions.
 */
#include <jni.h>
#include <stdlib.h>
#include <string.h>

#include "hunmin.h"

/*
 * Handles cross as a plain jlong.
 *
 * libhunmin hands out opaque pointers and JNI has no pointer type, so the
 * address is carried as an integer and cast back on arrival. Nothing here
 * wraps it in a jobject or boxes it: a boxed handle would need a second
 * lifetime mechanism (a jobject the GC can collect) on top of the one libhunmin
 * already documents, and two mechanisms disagree. So the Kotlin side owns the
 * handle, closes it in `close()`, and never stores one in a field that
 * outlives the service's engine.
 *
 * There is no magic-value check on a zero or stale handle: libhunmin handles
 * every NULL and returns "" or 0 (see str_or_empty and each guard below), so
 * a zero handle degrades to "no text" instead of crashing. That is deliberate
 * -- the fcitx5 addon defends some call sites and not others for the same
 * reason (docs/DESIGN-FRONTEND.md Part B §3, A9).
 */

/* --- strings --------------------------------------------------------------
 *
 * Every string crossing back to Java goes through NewStringUTF, which takes
 * *modified* UTF-8. libhunmin returns well-formed UTF-8, so the only thing
 * that can go wrong is an embedded NUL — which cannot occur, because the
 * engine's strings are C strings and a NUL would have ended the read. The
 * check is therefore not paranoia about the engine, it is a refusal to hand a
 * silently truncated string to the IME: hunmin_ic_commit() is a destructive
 * read, so a string cut short here is a character the user typed and can never
 * get back.
 *
 * The empty-string-on-error rule comes from hunmin.h, which promises "" (never
 * NULL) for every out-of-range and NULL-input path, so Kotlin never has to
 * null-check and cannot accidentally commit "null" as text.
 */
static jstring str_or_empty(JNIEnv *env, const char *s) {
    if (!s) return (*env)->NewStringUTF(env, "");
    size_t n = strlen(s);
    if (n == 0) return (*env)->NewStringUTF(env, "");
    /* Reject a truncated tail rather than commit mojibake. Mirrors what
     * hunmin_ic_commit_text() itself does to its input. */
    const unsigned char *u = (const unsigned char *)s;
    for (size_t i = 0; i < n; i++) {
        if (u[i] == 0xc0 || u[i] == 0xc1) return (*env)->NewStringUTF(env, "");
    }
    return (*env)->NewStringUTF(env, s);
}

/* The engine emits conjoining jamo (issue #239); this frontend converts to
 * modern precomposed syllables before handing text to Android. */
static jstring precomposed_or_empty(JNIEnv *env, const char *s) {
    if (!s || !*s) return str_or_empty(env, s);
    size_t n = strlen(s) + 1;
    char *buf = malloc(n);
    if (!buf) return str_or_empty(env, s);
    if (hunmin_text_precompose(s, buf, n) < 0) {
        free(buf);
        return str_or_empty(env, s);
    }
    jstring out = str_or_empty(env, buf);
    free(buf);
    return out;
}

static char *dup_java_string(JNIEnv *env, jstring s) {
    if (!s) return NULL;
    const char *c = (*env)->GetStringUTFChars(env, s, NULL);
    if (!c) return NULL;
    char *out = strdup(c);
    (*env)->ReleaseStringUTFChars(env, s, c);
    return out;
}

/* ===================== hunmin_ctx ======================================= */

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCtxNew(JNIEnv *env, jclass k, jstring data_dir) {
    (void)k;
    char *dir = dup_java_string(env, data_dir);
    /* One explicit search path rather than the HUNMIN_DATA_PATH env var: an IME
     * runs inside someone else's process under their app sandbox, and mutating
     * the environment to communicate with your own library is both rude and
     * racy if two contexts are ever created. dirs[] is consumed only here. */
    const char *dirs[1];
    hunmin_ctx *ctx = NULL;
    if (dir) {
        dirs[0] = dir;
        ctx = hunmin_ctx_new(dirs, 1);
        free(dir);
    }
    return (jlong)(intptr_t)ctx;
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCtxFree(JNIEnv *env, jclass k, jlong ctx) {
    (void)env;
    (void)k;
    hunmin_ctx_free((hunmin_ctx *)(intptr_t)ctx);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayoutCount(JNIEnv *env, jclass k, jlong ctx) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return c ? (jint)hunmin_ctx_layout_count(c) : 0;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayoutId(JNIEnv *env, jclass k, jlong ctx, jint i) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    const char *s = (c && i >= 0) ? hunmin_ctx_layout_id(c, i) : NULL;
    return str_or_empty(env, s);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayoutName(JNIEnv *env, jclass k, jlong ctx, jint i, jstring lang) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    if (!c || i < 0) return (*env)->NewStringUTF(env, "");
    const char *l = NULL;
    if (lang) {
        char *tmp = dup_java_string(env, lang);
        l = tmp;
        const char *s = hunmin_ctx_layout_name(c, i, l);
        free(tmp);
        return str_or_empty(env, s);
    }
    return str_or_empty(env, hunmin_ctx_layout_name(c, i, NULL));
}

JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayoutSupported(JNIEnv *env, jclass k, jlong ctx, jint i) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return (c && i >= 0 && hunmin_ctx_layout_supported(c, i)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayoutMode(JNIEnv *env, jclass k, jlong ctx, jint i) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return str_or_empty(env, (c && i >= 0) ? hunmin_ctx_layout_mode(c, i) : NULL);
}

/* B3's data gate as the settings row needs it (issue #169): "installed / not
 * installed" for the modes word list, answered by the same directory search the
 * other data tables use. Paired with nativeLayerGetOption(layer, "autoswitch")
 * it is what tells "off, chosen" (0, present) from "off, data missing" (0,
 * absent) -- the frontend must not run a presence test of its own. */
JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCtxAutoswitchDataPresent(JNIEnv *env, jclass k, jlong ctx) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return (c && hunmin_ctx_autoswitch_data_present(c)) ? JNI_TRUE : JNI_FALSE;
}

/* ===================== hunmin_ic ======================================== */

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeIcNew(JNIEnv *env, jclass k, jlong ctx, jstring layout) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    char *id = dup_java_string(env, layout);
    if (!id) return 0;
    hunmin_ic *ic = hunmin_ic_new(c, id);
    free(id);
    return (jlong)(intptr_t)ic;
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeIcFree(JNIEnv *env, jclass k, jlong ic) {
    (void)env;
    (void)k;
    hunmin_ic_free((hunmin_ic *)(intptr_t)ic);
}

JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeProcess(JNIEnv *env, jclass k, jlong ic, jint ch) {
    (void)env;
    (void)k;
    hunmin_ic *i = (hunmin_ic *)(intptr_t)ic;
    return (i && hunmin_ic_process(i, (uint32_t)ch)) ? JNI_TRUE : JNI_FALSE;
}

/* The explicit-modifier entry the adapter's onKey uses since issue #105:
 * base is the UNSHIFTED US-QWERTY character and shift is the AOSP
 * META_SHIFT_ON bit, verbatim -- the CapsLock×Shift case endpoint lives in
 * hunmin_ic_process_key, not in any adapter layer. The legacy nativeProcess
 * above stays: the tier C trace runner (TraceEmit) replays the android
 * corpus's engine-character events through it. */
JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeProcessKey(JNIEnv *env, jclass k, jlong ic, jint base, jint shift) {
    (void)env;
    (void)k;
    hunmin_ic *i = (hunmin_ic *)(intptr_t)ic;
    return (i && hunmin_ic_process_key(i, (uint32_t)base, (uint32_t)shift)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCommit(JNIEnv *env, jclass k, jlong ic) {
    (void)k;
    hunmin_ic *i = (hunmin_ic *)(intptr_t)ic;
    return precomposed_or_empty(env, i ? hunmin_ic_commit(i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativePreedit(JNIEnv *env, jclass k, jlong ic) {
    (void)k;
    hunmin_ic *i = (hunmin_ic *)(intptr_t)ic;
    return precomposed_or_empty(env, i ? hunmin_ic_preedit(i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeFlush(JNIEnv *env, jclass k, jlong ic) {
    (void)k;
    hunmin_ic *i = (hunmin_ic *)(intptr_t)ic;
    return precomposed_or_empty(env, i ? hunmin_ic_flush(i) : NULL);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeReset(JNIEnv *env, jclass k, jlong ic) {
    (void)env;
    (void)k;
    hunmin_ic *i = (hunmin_ic *)(intptr_t)ic;
    if (i) hunmin_ic_reset(i);
}

JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSetOption(JNIEnv *env, jclass k, jlong ic, jstring name, jint value) {
    (void)k;
    hunmin_ic *i = (hunmin_ic *)(intptr_t)ic;
    char *n = dup_java_string(env, name);
    if (!i || !n) return JNI_FALSE;
    jboolean ok = hunmin_ic_set_option(i, n, value) ? JNI_TRUE : JNI_FALSE;
    free(n);
    return ok;
}

/* Invariant 5 (PLAN.md): external text — voice input above all — must reach
 * the client verbatim and must NOT be fed through the jamo pipeline. The
 * JNI layer passes it straight to hunmin_ic_commit_text() and returns whatever
 * that produces, including the in-flight composition it committed first. The
 * temptation to "help" here (splitting, trimming, re-composing) is exactly the
 * bug invariant 5 exists to prevent, so there is deliberately no post-processing
 * between the call and the return.
 */
JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCommitText(JNIEnv *env, jclass k, jlong ic, jstring text) {
    (void)k;
    hunmin_ic *i = (hunmin_ic *)(intptr_t)ic;
    if (!i) return (*env)->NewStringUTF(env, "");
    char *t = dup_java_string(env, text);
    if (!t) return (*env)->NewStringUTF(env, "");
    const char *r = hunmin_ic_commit_text(i, t);
    free(t);
    return precomposed_or_empty(env, r);
}

/* ===================== hunmin_buffered_preedit ==========================
 *
 * The shared buffered/syllable layer (issue #128, docs/DESIGN-FRONTEND.md Part A
 * §5). JNI cannot return a struct, so a key's answer is read through three
 * calls on the same object: layerKey -> layerDelivered -> layerDisplay. They
 * are reads of state the layer already holds, not a second computation.
 *
 * "behavior" is the commit unit: "syllable" selects HUNMIN_COMMIT_PER_SYLLABLE,
 * anything else the buffered word (a typo must not silently change the unit).
 */

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerNew(JNIEnv *env, jclass k, jlong ctx, jstring hangul, jstring latin,
                                                                              jstring behavior) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    char *h = dup_java_string(env, hangul);
    char *l = latin ? dup_java_string(env, latin) : NULL;
    char *b = behavior ? dup_java_string(env, behavior) : NULL;
    if (!h) {
        free(l);
        free(b);
        return 0;
    }
    const int policy = (b && strcmp(b, "syllable") == 0) ? HUNMIN_COMMIT_PER_SYLLABLE : HUNMIN_COMMIT_AT_BOUNDARY;
    hunmin_buffered_preedit *p = hunmin_buffered_preedit_new(c, h, l, policy);
    free(h);
    free(l);
    free(b);
    /* ReqMode8's judgement needs the English list (ReqMode8, ruled 2026-11-01).
     * Loaded per layer from the context's own data dirs; absent data is a
     * normal state (B3) and every judgement then answers -1. */
    if (p) hunmin_buffered_preedit_load_english_shipped(p);
    return (jlong)(intptr_t)p;
}

/* The shared key rule (issue #128, decision C): the adapter maps the platform
 * key into the shared vocabulary and this answers what it means. The precedence
 * is asserted once, in tier A's engine-key-rule. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerClassify(JNIEnv *env, jclass k, jlong layer, jint base, jint shift,
                                                                                 jint mods, jint id, jboolean candidates_open,
                                                                                 jboolean language_key) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return (jint)HUNMIN_KEY_BOUNDARY_PASS;
    hunmin_key_event ev;
    memset(&ev, 0, sizeof ev);
    ev.base = (uint32_t)base;
    ev.shift = (uint32_t)shift;
    ev.mods = (uint32_t)mods;
    ev.id = (hunmin_key_id)id;
    ev.candidates_open = candidates_open ? 1 : 0;
    ev.language_key = language_key ? 1 : 0;
    return (jint)hunmin_buffered_preedit_classify(l, &ev);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerFree(JNIEnv *env, jclass k, jlong layer) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit_free((hunmin_buffered_preedit *)(intptr_t)layer);
}

JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerKey(JNIEnv *env, jclass k, jlong layer, jint base, jint shift) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return (l && hunmin_buffered_preedit_process_key(l, (uint32_t)base, (uint32_t)shift, NULL)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerDelivered(JNIEnv *env, jclass k, jlong layer) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return precomposed_or_empty(env, l ? hunmin_buffered_preedit_delivered(l) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerDisplay(JNIEnv *env, jclass k, jlong layer) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return precomposed_or_empty(env, l ? hunmin_buffered_preedit_display(l) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerCommitWord(JNIEnv *env, jclass k, jlong layer) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return precomposed_or_empty(env, l ? hunmin_buffered_preedit_commit_word(l) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerExternalText(JNIEnv *env, jclass k, jlong layer, jstring text) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return (*env)->NewStringUTF(env, "");
    char *x = dup_java_string(env, text);
    if (!x) return (*env)->NewStringUTF(env, "");
    const char *out = hunmin_buffered_preedit_external_text(l, x);
    free(x);
    return precomposed_or_empty(env, out);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerReset(JNIEnv *env, jclass k, jlong layer) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (l) hunmin_buffered_preedit_reset(l);
}

JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerSetOption(JNIEnv *env, jclass k, jlong layer, jstring name, jint value) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    char *n = dup_java_string(env, name);
    if (!l || !n) {
        free(n);
        return JNI_FALSE;
    }
    jboolean ok = hunmin_buffered_preedit_set_option(l, n, value) ? JNI_TRUE : JNI_FALSE;
    free(n);
    return ok;
}

/* ReqMode13's read half (issue #165): the settings row asks the ENGINE what the
 * value is instead of keeping a copy. Returns a one-element array -- the value
 * -- or NULL for a name the engine does not know, so "unknown name" is
 * distinguishable from "-1, the layout default" (a real value of w/W/z/H/h).
 * An int[] rather than a sentinel because the option surface already uses every
 * int, and a sentinel there would be a second spelling of the same ambiguity. */
JNIEXPORT jintArray JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerGetOption(JNIEnv *env, jclass k, jlong layer, jstring name) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    char *n = dup_java_string(env, name);
    if (!l || !n) {
        free(n);
        return NULL;
    }
    int value = 0;
    const bool ok = hunmin_buffered_preedit_get_option(l, n, &value);
    free(n);
    if (!ok) return NULL;
    jintArray out = (*env)->NewIntArray(env, 1);
    if (!out) return NULL;
    const jint one[1] = {(jint)value};
    (*env)->SetIntArrayRegion(env, out, 0, 1, one);
    return out;
}

/* The language action (FE7): the layer performs the boundary, the switch and
 * the other layout's attach, so this adapter does not own a mode of its own.
 * Returns 1 when the layer switched, 0 when it is a one-language frontend. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerToggleLanguage(JNIEnv *env, jclass k, jlong layer) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l)
        return 0;
    return (jint)hunmin_buffered_preedit_toggle_language(l, NULL);
}

/* The language the layer is in now (HUNMIN_LANGUAGE_*). */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerLanguage(JNIEnv *env, jclass k, jlong layer) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_language(l) : 0;
}

/* ReqMode8's judgement, taken once per key (ruled 2026-11-01, issue #164): the ENGINE
 * judges and has already delivered the word in the judged language, this is the
 * MODE half. HUNMIN_LANGUAGE_* = adopt that mode now, -1 = nothing to do. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerTakeJudgement(JNIEnv *env, jclass k, jlong layer) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_take_judgement(l) : -1;
}

/* ===================== hanja candidates (P3) ============================ */

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestCount(JNIEnv *env, jclass k, jlong ctx, jstring hangul) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    if (!c) return 0;
    char *h = dup_java_string(env, hangul);
    if (!h) return 0;
    jint n = (jint)hunmin_suggest_count(c, h);
    free(h);
    return n;
}

/* FE22 reverse selection: a selected Hanja string -> Hangul readings. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestReverse(JNIEnv *env, jclass k, jlong ctx, jstring hanja) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    if (!c) return 0;
    char *h = dup_java_string(env, hanja);
    if (!h) return 0;
    jint n = (jint)hunmin_suggest_reverse(c, h);
    free(h);
    return n;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestText(JNIEnv *env, jclass k, jlong ctx, jint i) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return str_or_empty(env, c ? hunmin_suggest_text(c, i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestDetail(JNIEnv *env, jclass k, jlong ctx, jint i) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return str_or_empty(env, c ? hunmin_suggest_detail(c, i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestKind(JNIEnv *env, jclass k, jlong ctx, jint i) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return str_or_empty(env, c ? hunmin_suggest_kind(c, i) : NULL);
}

/* FE21's prefix round (issue #303): the adapter reads these four beside the
 * existing list accessors, so a partial selection can split the buffer without
 * any per-frontend Hanja knowledge. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestPrefix(JNIEnv *env, jclass k, jlong ctx, jstring hangul) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    if (!c) return 0;
    char *h = dup_java_string(env, hangul);
    if (!h) return 0;
    jint n = (jint)hunmin_suggest_prefix(c, h);
    free(h);
    return n;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestStep(JNIEnv *env, jclass k, jlong ctx, jint delta) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return c ? (jint)hunmin_suggest_step(c, (int)delta) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestConsumed(JNIEnv *env, jclass k, jlong ctx, jint i) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return c ? (jint)hunmin_suggest_consumed(c, (int)i) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeSuggestCancel(JNIEnv *env, jclass k, jlong ctx) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return c ? (jint)hunmin_suggest_cancel(c) : 0;
}

/* FE21's frontend-neutral conversion session (issue #303): the core owns the
 * split; Kotlin only renders and routes keys. */
JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionNew(JNIEnv *env, jclass k, jlong ctx) {
    (void)env;
    (void)k;
    return (jlong)(intptr_t)hunmin_conversion_new((hunmin_ctx *)(intptr_t)ctx);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionFree(JNIEnv *env, jclass k, jlong conv) {
    (void)env;
    (void)k;
    hunmin_conversion_free((hunmin_conversion *)(intptr_t)conv);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionBegin(JNIEnv *env, jclass k, jlong conv, jstring buffer) {
    (void)k;
    char *b = dup_java_string(env, buffer);
    if (!b) return 0;
    jint n = (jint)hunmin_conversion_begin((hunmin_conversion *)(intptr_t)conv, b);
    free(b);
    return n;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionSelect(JNIEnv *env, jclass k, jlong conv, jstring text, jint consumed) {
    (void)k;
    char *t = dup_java_string(env, text);
    if (!t) return -1;
    jint n = (jint)hunmin_conversion_select((hunmin_conversion *)(intptr_t)conv, t, (int)consumed);
    free(t);
    return n;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionFinish(JNIEnv *env, jclass k, jlong conv) {
    (void)k;
    return precomposed_or_empty(env, hunmin_conversion_finish((hunmin_conversion *)(intptr_t)conv));
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionCancel(JNIEnv *env, jclass k, jlong conv) {
    (void)env;
    (void)k;
    hunmin_conversion_cancel((hunmin_conversion *)(intptr_t)conv);
}

JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionActive(JNIEnv *env, jclass k, jlong conv) {
    (void)env;
    (void)k;
    return hunmin_conversion_active((const hunmin_conversion *)(intptr_t)conv) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionDisplay(JNIEnv *env, jclass k, jlong conv) {
    (void)k;
    return precomposed_or_empty(env, hunmin_conversion_display((const hunmin_conversion *)(intptr_t)conv));
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConversionRound(JNIEnv *env, jclass k, jlong conv) {
    (void)k;
    return precomposed_or_empty(env, hunmin_conversion_round((const hunmin_conversion *)(intptr_t)conv));
}

/* --- special functions -----------------------------------------------------
 *
 * The ruling of 2026-10-31: modifier + 한/영 is the namespace for special
 * functions, the ENGINE owns which chord means which function, and the frontend
 * implements the function and may refuse it. That split needs exactly one thing
 * here: the engine calls back into Kotlin for supports/perform, the same host
 * shape the TSF frontend installs with plain function pointers. Nothing in this
 * file decides WHICH function a chord means -- that is hunmin.h's table and
 * hunmin_buffered_preedit_special()'s loop, shared with the other two frontends.
 *
 * One host per process, not per layer: the IME service is a singleton, and a
 * per-layer host would leave a freed layer pointing at whatever object was
 * registered first (the Kotlin handle would outlive it).
 */
static JavaVM *g_vm = NULL;
static jobject g_special_host = NULL;
static jmethodID g_special_supports = NULL;
static jmethodID g_special_perform = NULL;

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    g_vm = vm;
    return JNI_VERSION_1_6;
}

static JNIEnv *special_env(void) {
    JNIEnv *env = NULL;
    if (!g_vm) return NULL;
    if ((*g_vm)->GetEnv(g_vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) return NULL;
    return env;
}

static int special_supports_cb(void *user, hunmin_special_function fn) {
    (void)user;
    JNIEnv *env = special_env();
    if (!env || !g_special_host || !g_special_supports) return 0;
    jboolean r = (*env)->CallBooleanMethod(env, g_special_host, g_special_supports, (jint)fn);
    /* A Kotlin exception in a host callback must not unwind through the engine:
     * the engine is C and has no notion of a pending exception. Treated as a
     * refusal, which is the safe direction -- the key then passes through
     * instead of being swallowed by a half-run function. */
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
        return 0;
    }
    return r ? 1 : 0;
}

static void special_perform_cb(void *user, hunmin_special_function fn) {
    (void)user;
    JNIEnv *env = special_env();
    if (!env || !g_special_host || !g_special_perform) return;
    (*env)->CallVoidMethod(env, g_special_host, g_special_perform, (jint)fn);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
}

/* nativeLayerSpecialHost(layer, host) — host is a HunminSpecialHost, or null to
 * unregister. The object is held by a global reference until the next call: the
 * Kotlin side keeps the instance alive for the service's lifetime, and this
 * reference is what makes that a rule rather than a hope. */
JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerSpecialHost(JNIEnv *env, jclass k, jlong layer, jobject host) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;

    if (g_special_host) {
        (*env)->DeleteGlobalRef(env, g_special_host);
        g_special_host = NULL;
    }
    g_special_supports = NULL;
    g_special_perform = NULL;
    if (!l) return;

    if (!host) {
        hunmin_buffered_preedit_special_host(l, NULL);
        return;
    }

    jclass cls = (*env)->GetObjectClass(env, host);
    /* GetMethodID THROWS when the member is absent: ART raises
     * NoSuchMethodError and leaves it PENDING. Calling the second lookup with
     * an exception already pending aborts the process —
     *   'Throwing new exception ... with unexpected pending exception'
     * SIGABRT, measured 2026-11-07 on a release build whose shrinker had
     * renamed these two methods. So each lookup is followed by its own check
     * and clear, and the "cannot find the callbacks" branch below stays a
     * refusal instead of a crash. */
    jmethodID supports = (*env)->GetMethodID(env, cls, "specialSupports", "(I)Z");
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        supports = NULL;
    }
    jmethodID perform = supports ? (*env)->GetMethodID(env, cls, "specialPerform", "(I)V") : NULL;
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        perform = NULL;
    }
    (*env)->DeleteLocalRef(env, cls);
    if (!supports || !perform) {
        /* Registering a host whose callbacks cannot be found would answer
         * "refused" for every chord and look like a platform limitation. Refuse
         * to register instead, so the frontend's bug is a null host. */
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        hunmin_buffered_preedit_special_host(l, NULL);
        return;
    }
    g_special_host = (*env)->NewGlobalRef(env, host);
    g_special_supports = supports;
    g_special_perform = perform;

    hunmin_special_host h;
    memset(&h, 0, sizeof h);
    h.supports = special_supports_cb;
    h.perform = special_perform_cb;
    hunmin_buffered_preedit_special_host(l, &h);
}

static void special_event(hunmin_key_event *ev, jint base, jint shift, jint mods) {
    memset(ev, 0, sizeof *ev);
    ev->base = (uint32_t)base;
    ev->shift = (uint32_t)shift;
    ev->mods = (uint32_t)mods;
    ev->id = HUNMIN_KEY_TEXT;
    /* The whole point of the entry point: the caller matched its 한/영 binding
     * for this key. The engine checks the chord and the table from here. */
    ev->language_key = 1;
}

/* >0 the function performed, -1 bound but this frontend refuses, 0 not a chord. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerSpecial(JNIEnv *env, jclass k, jlong layer, jint base, jint shift, jint mods) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return 0;
    hunmin_key_event ev;
    special_event(&ev, base, shift, mods);
    return (jint)hunmin_buffered_preedit_special(l, &ev);
}

/* The same three answers WITHOUT calling the host -- a platform "test" phase. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerSpecialPeek(JNIEnv *env, jclass k, jlong layer, jint base, jint shift, jint mods) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return 0;
    hunmin_key_event ev;
    special_event(&ev, base, shift, mods);
    return (jint)hunmin_buffered_preedit_special_peek(l, &ev);
}

JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerSpecialBind(JNIEnv *env, jclass k, jlong layer, jint fn, jint mods) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return JNI_FALSE;
    return hunmin_buffered_preedit_special_bind(l, (hunmin_special_function)fn, (unsigned)mods) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerSpecialChord(JNIEnv *env, jclass k, jlong layer, jint fn) {
    (void)env;
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return 0;
    return (jint)hunmin_buffered_preedit_special_chord(l, (hunmin_special_function)fn);
}
