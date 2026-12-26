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
#include "hunmin_config.h"
#include <jni.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hunmin.h"
#ifdef HUNMIN_SUGGESTION_RECORD
#include "hunmin_suggestion_ingest.h"
#include "suggestion_ingest_internal.h"
#endif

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

/* Optional second data root (FE24 #463 §7): debug builds may pass
 * filesDir/hunmin-candidate so a sideloaded candidate fixture is found after
 * the shipped root; release always passes null/one root. Both are passed to
 * hunmin_ctx_new in order. */
JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCtxNewWithExtra(
        JNIEnv *env, jclass k, jstring data_dir, jstring extra_dir) {
    (void)k;
    char *dir = dup_java_string(env, data_dir);
    char *extra = extra_dir ? dup_java_string(env, extra_dir) : NULL;
    const char *dirs[2];
    int n = 0;
    if (dir) dirs[n++] = dir;
    if (extra && *extra) dirs[n++] = extra;
    hunmin_ctx *ctx = n > 0 ? hunmin_ctx_new(dirs, n) : NULL;
    free(dir);
    free(extra);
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

/* Combined autoswitch data status (#482, SPEC-MODES ReqMode8 / design §5.4):
 * append-only pass-through of hunmin_ctx_autoswitch_data_status so the
 * Android settings row can name the specific missing/broken component. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCtxAutoswitchDataStatus(JNIEnv *env, jclass k, jlong ctx) {
    (void)env;
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    return c ? (jint)hunmin_ctx_autoswitch_data_status(c) : (jint)HUNMIN_AUTOSWITCH_DATA_ERROR;
}

/* #498/FE26: append-only candidate data status query for config dependency rows. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCtxCandidateDataStatus(
        JNIEnv *env, jclass k, jlong ctx, jstring surface, jstring layout) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    if (!c) return (jint)HUNMIN_CANDIDATE_DATA_ERROR;
    char *s = dup_java_string(env, surface);
    char *l = dup_java_string(env, layout);
    jint status = (jint)hunmin_ctx_candidate_data_status(c, s ? s : "onscreen", l ? l : "");
    free(s);
    free(l);
    return status;
}

/* FE24 context-level candidate prepare (#463 §3.2): mechanical pass-through
 * to hunmin_ctx_candidate_prepare; no layer pointer and no policy here. */
JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCtxCandidatePrepare(
        JNIEnv *env, jclass k, jlong ctx, jstring surface, jstring layout) {
    (void)k;
    hunmin_ctx *c = (hunmin_ctx *)(intptr_t)ctx;
    if (!c) return JNI_FALSE;
    char *s = dup_java_string(env, surface);
    char *l = dup_java_string(env, layout);
    jboolean ok = (s && l && hunmin_ctx_candidate_prepare(c, s, l)) ? JNI_TRUE : JNI_FALSE;
    free(s);
    free(l);
    return ok;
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

/* Read-only app-private user dictionary (#482 §2.4): a mechanical pass-through
 * at layer creation/rebuild. Missing file is -1 (normal); malformed/caps 0;
 * loaded 1. No writer or editor exists here. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeLayerLoadUserWords(
        JNIEnv *env, jclass k, jlong layer, jstring path) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return -1;
    char *p = dup_java_string(env, path);
    if (!p) return -1;
    jint rc = (jint)hunmin_buffered_preedit_load_user_words(l, p);
    free(p);
    return rc;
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

/* ===================== FE24 candidate model (mechanical pass-through) ==== */

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidatePrepare(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_prepare(l) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateRefresh(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_refresh(l) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateCount(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_count(l) : 0;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateText(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return precomposed_or_empty(env, l ? hunmin_buffered_preedit_candidate_text(l, (int)i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateKind(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return str_or_empty(env, l ? hunmin_buffered_preedit_candidate_kind(l, (int)i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateCause(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return str_or_empty(env, l ? hunmin_buffered_preedit_candidate_cause(l, (int)i) : NULL);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateFirstError(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_first_error(l, (int)i) : -1;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateGuard(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_guard(l, (int)i) : 0;
}

/* Candidate axes and shown mapping (#482 FE24): append-only mechanical
 * pass-throughs of the engine's single shown-list source of truth. */
JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateLanguage(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return str_or_empty(env, l ? hunmin_buffered_preedit_candidate_language(l, (int)i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateSourceKind(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return str_or_empty(env, l ? hunmin_buffered_preedit_candidate_source_kind(l, (int)i) : NULL);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateOpposite(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_opposite(l, (int)i) : -1;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateShownCount(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_shown_count(l) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateShownIndex(
        JNIEnv *env, jclass k, jlong layer, jint rank) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_shown_index(l, (int)rank) : -1;
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateConfidence(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jdouble)hunmin_buffered_preedit_candidate_confidence(l, (int)i) : (jdouble)NAN;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateListGuard(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_list_guard(l) : 0;
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateFeature(
        JNIEnv *env, jclass k, jlong layer, jint i, jstring name) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    char *n = dup_java_string(env, name);
    double v = (l && n) ? hunmin_buffered_preedit_candidate_feature(l, (int)i, n)
                        : (double)NAN;
    free(n);
    return (jdouble)v;
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateScore(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jdouble)hunmin_buffered_preedit_candidate_score(l, (int)i) : (jdouble)NAN;
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMargin(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jdouble)hunmin_buffered_preedit_candidate_margin(l) : (jdouble)NAN;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateModelVersion(
        JNIEnv *env, jclass k, jlong layer) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return str_or_empty(env, l ? hunmin_buffered_preedit_candidate_model_version(l) : NULL);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateTypedKeyCount(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_typed_key_count(l) : 0;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateTypedWord(
        JNIEnv *env, jclass k, jlong layer) {
    (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return precomposed_or_empty(env, l ? hunmin_buffered_preedit_candidate_typed_word(l) : NULL);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateChoose(
        JNIEnv *env, jclass k, jlong layer, jint i) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return 0;
    hunmin_key_result out;
    memset(&out, 0, sizeof out);
    return hunmin_buffered_preedit_candidate_choose(l, (int)i, &out) ? 1 : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateChooseAt(
        JNIEnv *env, jclass k, jlong layer, jint i, jlong expected_generation) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l) return 0;
    hunmin_key_result out;
    memset(&out, 0, sizeof out);
    return hunmin_buffered_preedit_candidate_choose_at(
               l, (int)i, (uint64_t)expected_generation, &out) ? 1 : 0;
}

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateListGeneration(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jlong)hunmin_buffered_preedit_candidate_list_generation(l) : 0;
}

/* #339 deferred mixed scheduler pass-throughs (request compute is worker-safe
 * and touches only the immutable request + prepared-data view). */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedPending(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    return l ? (jint)hunmin_buffered_preedit_candidate_mixed_pending(l) : 0;
}

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedRequestNew(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    hunmin_mixed_request *req = NULL;
    if (!l || !hunmin_buffered_preedit_candidate_mixed_request_new(l, &req) || !req)
        return 0;
    return (jlong)(intptr_t)req;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedRequestCompute(
        JNIEnv *env, jclass k, jlong req, jint max_splits) {
    (void)env; (void)k;
    if (!req) return 0;
    return (jint)hunmin_buffered_preedit_candidate_mixed_request_compute(
        (hunmin_mixed_request *)(intptr_t)req, (int)max_splits);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedRequestRelease(
        JNIEnv *env, jclass k, jlong req) {
    (void)env; (void)k;
    if (req)
        hunmin_buffered_preedit_candidate_mixed_request_release(
            (hunmin_mixed_request *)(intptr_t)req);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedRequestCancel(
        JNIEnv *env, jclass k, jlong req) {
    (void)env; (void)k;
    if (req)
        hunmin_buffered_preedit_candidate_mixed_request_cancel(
            (hunmin_mixed_request *)(intptr_t)req);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedDiscard(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (l) hunmin_buffered_preedit_candidate_mixed_discard(l);
}

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageListGeneration(
        JNIEnv *env, jclass k, jlong staged) {
    (void)env; (void)k;
    return staged ? (jlong)hunmin_buffered_preedit_candidate_mixed_stage_list_generation(
                        (const hunmin_mixed_stage *)(intptr_t)staged) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageCount(
        JNIEnv *env, jclass k, jlong staged) {
    (void)env; (void)k;
    return staged ? (jint)hunmin_buffered_preedit_candidate_mixed_stage_count(
                        (const hunmin_mixed_stage *)(intptr_t)staged) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageShownCount(
        JNIEnv *env, jclass k, jlong staged) {
    (void)env; (void)k;
    return staged ? (jint)hunmin_buffered_preedit_candidate_mixed_stage_shown_count(
                        (const hunmin_mixed_stage *)(intptr_t)staged) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageShownIndex(
        JNIEnv *env, jclass k, jlong staged, jint rank) {
    (void)env; (void)k;
    return staged ? (jint)hunmin_buffered_preedit_candidate_mixed_stage_shown_index(
                        (const hunmin_mixed_stage *)(intptr_t)staged, (int)rank) : -1;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageText(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)k;
    return precomposed_or_empty(env, staged ?
        hunmin_buffered_preedit_candidate_mixed_stage_text(
            (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageKind(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)k;
    return str_or_empty(env, staged ?
        hunmin_buffered_preedit_candidate_mixed_stage_kind(
            (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageCause(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)k;
    return str_or_empty(env, staged ?
        hunmin_buffered_preedit_candidate_mixed_stage_cause(
            (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : NULL);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageFirstError(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)env; (void)k;
    return staged ? (jint)hunmin_buffered_preedit_candidate_mixed_stage_first_error(
                        (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : -1;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageGuard(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)env; (void)k;
    return staged ? (jint)hunmin_buffered_preedit_candidate_mixed_stage_guard(
                        (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : 0;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageListGuard(
        JNIEnv *env, jclass k, jlong staged) {
    (void)env; (void)k;
    return staged ? (jint)hunmin_buffered_preedit_candidate_mixed_stage_list_guard(
                        (const hunmin_mixed_stage *)(intptr_t)staged) : 0;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageLanguage(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)k;
    return str_or_empty(env, staged ?
        hunmin_buffered_preedit_candidate_mixed_stage_language(
            (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageSourceKind(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)k;
    return str_or_empty(env, staged ?
        hunmin_buffered_preedit_candidate_mixed_stage_source_kind(
            (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : NULL);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageOpposite(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)env; (void)k;
    return staged ? (jint)hunmin_buffered_preedit_candidate_mixed_stage_opposite(
                        (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : -1;
}

static jdouble mixed_stage_feature(jlong staged, jint i, const char *name) {
    if (!staged || !name) return 0.0;
    double v = hunmin_buffered_preedit_candidate_mixed_stage_feature(
        (const hunmin_mixed_stage *)(intptr_t)staged, (int)i, name);
    return (jdouble)v;
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageFrequency(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)env; (void)k;
    return mixed_stage_feature(staged, i, "frequency");
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageContext(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)env; (void)k;
    return mixed_stage_feature(staged, i, "context");
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageEditCost(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)env; (void)k;
    return mixed_stage_feature(staged, i, "edit_cost");
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageScore(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)env; (void)k;
    return staged ? (jdouble)hunmin_buffered_preedit_candidate_mixed_stage_score(
                        (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : 0.0;
}

JNIEXPORT jdouble JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageConfidence(
        JNIEnv *env, jclass k, jlong staged, jint i) {
    (void)env; (void)k;
    return staged ? (jdouble)hunmin_buffered_preedit_candidate_mixed_stage_confidence(
                        (const hunmin_mixed_stage *)(intptr_t)staged, (int)i) : 0.0;
}

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedPreparePublish(
        JNIEnv *env, jclass k, jlong layer, jlong req) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l || !req) return 0;
    hunmin_mixed_stage *staged = NULL;
    if (!hunmin_buffered_preedit_candidate_mixed_prepare_publish(
            l, (hunmin_mixed_request *)(intptr_t)req, &staged) || !staged)
        return 0;
    return (jlong)(intptr_t)staged;
}

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedCommitPublish(
        JNIEnv *env, jclass k, jlong layer, jlong staged) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (!l || !staged) return 0;
    return (jlong)hunmin_buffered_preedit_candidate_mixed_commit_publish(
        l, (hunmin_mixed_stage *)(intptr_t)staged);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateMixedStageDiscard(
        JNIEnv *env, jclass k, jlong staged) {
    (void)env; (void)k;
    if (staged)
        hunmin_buffered_preedit_candidate_mixed_stage_discard(
            (hunmin_mixed_stage *)(intptr_t)staged);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateContextClear(
        JNIEnv *env, jclass k, jlong layer) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (l) hunmin_buffered_preedit_candidate_context_clear(l);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeCandidateSuspend(
        JNIEnv *env, jclass k, jlong layer, jboolean suspended) {
    (void)env; (void)k;
    hunmin_buffered_preedit *l = (hunmin_buffered_preedit *)(intptr_t)layer;
    if (l) hunmin_buffered_preedit_candidate_suspend(l, suspended ? 1 : 0);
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

/* ===================== FE25 suggestion ingest (opt-in only) =================== */
#ifdef HUNMIN_SUGGESTION_RECORD
typedef struct jni_key_adapter {
    JavaVM *vm;
    jobject vault; /* global ref to SuggestionKeyVault */
    uint8_t lease_buf[32];
    jobject lease_obj; /* local ref valid for the enclosing native wrapper */
    uint64_t generation;
} jni_key_adapter;

typedef struct jni_ingest_handle {
    hunmin_suggestion_ingest_state *ing;
    jni_key_adapter adapter;
} jni_ingest_handle;

static __thread JNIEnv *g_ingest_env = NULL;

static JNIEnv *ingest_env_enter(JNIEnv *env) {
    JNIEnv *prev = g_ingest_env;
    g_ingest_env = env;
    return prev;
}
static void ingest_env_leave(JNIEnv *prev) { g_ingest_env = prev; }

static JNIEnv *adapter_env(jni_key_adapter *a) {
    if (g_ingest_env) return g_ingest_env;
    if (a && a->vm) {
        JNIEnv *env = NULL;
        if ((*a->vm)->GetEnv(a->vm, (void **)&env, JNI_VERSION_1_6) == JNI_OK)
            return env;
    }
    return NULL;
}

/* Release a Kotlin vault lease and its local ref on every path after
 * SuggestionKeyVault.acquire() succeeded (the Kotlin guard is held). */
static void adapter_release_lease_obj(JNIEnv *env, jobject vault, jobject lease) {
    if (!env || !lease) return;
    if (vault) {
        jclass vcls = (*env)->GetObjectClass(env, vault);
        if (vcls) {
            jmethodID rel = (*env)->GetMethodID(env, vcls, "release",
                "(Lorg/hunmin/ime/SuggestionKeyVault$Lease;)V");
            if (rel) {
                (*env)->CallVoidMethod(env, vault, rel, lease);
                if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
            } else {
                (*env)->ExceptionClear(env);
            }
            (*env)->DeleteLocalRef(env, vcls);
        } else {
            (*env)->ExceptionClear(env);
        }
    }
    (*env)->DeleteLocalRef(env, lease);
}

static int adapter_acquire(void *user, hunmin_suggestion_key_lease *out) {
    jni_key_adapter *a = (jni_key_adapter *)user;
    if (!a || !out || !a->vault) return -1;
    JNIEnv *env = adapter_env(a);
    if (!env) return -1;
    if (a->lease_obj) return -1; /* acquire/release must be balanced */
    jclass cls = (*env)->GetObjectClass(env, a->vault);
    if (!cls) return -1;
    jmethodID mid = (*env)->GetMethodID(env, cls, "acquire",
        "()Lorg/hunmin/ime/SuggestionKeyVault$Lease;");
    if (!mid) { (*env)->ExceptionClear(env); (*env)->DeleteLocalRef(env, cls); return -1; }
    jobject lease = (*env)->CallObjectMethod(env, a->vault, mid);
    (*env)->DeleteLocalRef(env, cls);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        if (lease) adapter_release_lease_obj(env, a->vault, lease);
        return -1;
    }
    if (!lease) return -1;
    jclass lcls = (*env)->GetObjectClass(env, lease);
    if (!lcls) {
        (*env)->ExceptionClear(env);
        adapter_release_lease_obj(env, a->vault, lease);
        return -1;
    }
    jfieldID fk = (*env)->GetFieldID(env, lcls, "key", "[B");
    jfieldID fg = (*env)->GetFieldID(env, lcls, "generation", "J");
    if (!fk || !fg) {
        (*env)->ExceptionClear(env);
        (*env)->DeleteLocalRef(env, lcls);
        adapter_release_lease_obj(env, a->vault, lease);
        return -1;
    }
    jbyteArray jb = (jbyteArray)(*env)->GetObjectField(env, lease, fk);
    jlong gen = (*env)->GetLongField(env, lease, fg);
    (*env)->DeleteLocalRef(env, lcls);
    if (!jb || (*env)->GetArrayLength(env, jb) != 32) {
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
        if (jb) (*env)->DeleteLocalRef(env, jb);
        adapter_release_lease_obj(env, a->vault, lease);
        return -1;
    }
    (*env)->GetByteArrayRegion(env, jb, 0, 32, (jbyte *)a->lease_buf);
    (*env)->DeleteLocalRef(env, jb);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        memset(a->lease_buf, 0, sizeof a->lease_buf);
        adapter_release_lease_obj(env, a->vault, lease);
        return -1;
    }
    a->lease_obj = lease;
    a->generation = (uint64_t)gen;
    out->key = a->lease_buf;
    out->generation = a->generation;
    return 0;
}

static void adapter_release(void *user, const hunmin_suggestion_key_lease *lease) {
    jni_key_adapter *a = (jni_key_adapter *)user;
    (void)lease;
    if (!a) return;
    memset(a->lease_buf, 0, sizeof a->lease_buf);
    if (!a->lease_obj) return;
    JNIEnv *env = adapter_env(a);
    if (env) adapter_release_lease_obj(env, a->vault, a->lease_obj);
    a->lease_obj = NULL;
    a->generation = 0;
}

static int jstr_to_u64(JNIEnv *env, jstring s, uint64_t *out) {
    if (!s) return -1;
    const char *c = (*env)->GetStringUTFChars(env, s, NULL);
    if (!c) { (*env)->DeleteLocalRef(env, s); return -1; }
    char *end = NULL;
    unsigned long long v = strtoull(c, &end, 10);
    int ok = end && *c && *end == 0;
    (*env)->ReleaseStringUTFChars(env, s, c);
    (*env)->DeleteLocalRef(env, s);
    if (!ok) return -1;
    *out = (uint64_t)v;
    return 0;
}

static int jstr_to_i32(JNIEnv *env, jstring s, int32_t *out) {
    if (!s) return -1;
    const char *c = (*env)->GetStringUTFChars(env, s, NULL);
    if (!c) { (*env)->DeleteLocalRef(env, s); return -1; }
    char *end = NULL;
    long v = strtol(c, &end, 10);
    int ok = end && *c && *end == 0;
    (*env)->ReleaseStringUTFChars(env, s, c);
    (*env)->DeleteLocalRef(env, s);
    if (!ok) return -1;
    *out = (int32_t)v;
    return 0;
}

static void jstr_copy(JNIEnv *env, jstring s, char *dst, size_t cap) {
    dst[0] = 0;
    if (!s) return;
    const char *c = (*env)->GetStringUTFChars(env, s, NULL);
    if (!c) { (*env)->DeleteLocalRef(env, s); return; }
    snprintf(dst, cap, "%s", c);
    (*env)->ReleaseStringUTFChars(env, s, c);
    (*env)->DeleteLocalRef(env, s);
}

static jstring jfields_at(JNIEnv *env, jobjectArray fields, jsize i) {
    if (i < 0 || i >= (*env)->GetArrayLength(env, fields)) return NULL;
    return (jstring)(*env)->GetObjectArrayElement(env, fields, i);
}

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestOpen(
        JNIEnv *env, jclass k, jstring dir, jstring model, jobject vault) {
    (void)k;
    if (!dir || !vault) return 0;
    JNIEnv *prev = ingest_env_enter(env);
    char *d = dup_java_string(env, dir);
    char *m = model ? dup_java_string(env, model) : NULL;
    jobject gref = (*env)->NewGlobalRef(env, vault);
    jni_ingest_handle *h = (jni_ingest_handle *)calloc(1, sizeof *h);
    if (h && gref && g_vm) {
        h->adapter.vm = g_vm;
        h->adapter.vault = gref;
        hunmin_suggestion_key_source src;
        src.user = &h->adapter;
        src.acquire = adapter_acquire;
        src.release = adapter_release;
        h->ing = hunmin_suggestion_ingest_new_with_key_source(
            d ? d : "", (m && *m) ? m : NULL, &src);
    }
    if (d) { memset(d, 0, strlen(d)); free(d); }
    if (m) free(m);
    if (!h || !h->ing) {
        if (gref) (*env)->DeleteGlobalRef(env, gref);
        if (h) { memset(h, 0, sizeof *h); free(h); }
        ingest_env_leave(prev);
        return 0;
    }
    ingest_env_leave(prev);
    return (jlong)(intptr_t)h;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestBegin(
        JNIEnv *env, jclass k, jlong handle) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return -1;
    JNIEnv *prev = ingest_env_enter(env);
    int rc = suggestion_ingest_tx_begin(h->ing);
    ingest_env_leave(prev);
    return (jint)rc;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestFinish(
        JNIEnv *env, jclass k, jlong handle, jlong now_wall_ms) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return -1;
    JNIEnv *prev = ingest_env_enter(env);
    int rc = suggestion_ingest_tx_finish(h->ing, (uint64_t)now_wall_ms);
    ingest_env_leave(prev);
    return (jint)rc;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestLoad(
        JNIEnv *env, jclass k, jlong handle, jlong now_wall_ms) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return -1;
    JNIEnv *prev = ingest_env_enter(env);
    int rc = hunmin_suggestion_ingest_load(h->ing, (uint64_t)now_wall_ms);
    ingest_env_leave(prev);
    return (jint)rc;
}

static int fill_suggestion_v1_fields(JNIEnv *env, jobjectArray f,
                                     hunmin_suggestion_record *r, uint16_t version) {
    int rc = 0;
    jstring j0 = jfields_at(env, f, 0);
    jstring j1 = jfields_at(env, f, 1);
    jstring j2 = jfields_at(env, f, 2);
    jstring j3 = jfields_at(env, f, 3);
    jstring j4 = jfields_at(env, f, 4);
    jstring j5 = jfields_at(env, f, 5);
    jstring j6 = jfields_at(env, f, 6);
    jstring j7 = jfields_at(env, f, 7);
    jstring j8 = jfields_at(env, f, 8);
    jstring j9 = jfields_at(env, f, 9);
    jstring j10 = jfields_at(env, f, 10);
    jstring j11 = jfields_at(env, f, 11);
    jstring j12 = jfields_at(env, f, 12);
    jstring j13 = jfields_at(env, f, 13);
    jstring j14 = jfields_at(env, f, 14);
    jstring j15 = jfields_at(env, f, 15);
    jstring j16 = jfields_at(env, f, 16);
    jstring j17 = jfields_at(env, f, 17);
    jstring j18 = jfields_at(env, f, 18);
    jstring j19 = jfields_at(env, f, 19);
    jstring j20 = jfields_at(env, f, 20);
    jstring j21 = jfields_at(env, f, 21);
    jstring j22 = jfields_at(env, f, 22);
    jstring j23 = jfields_at(env, f, 23);
    jstring j24 = jfields_at(env, f, 24);
    jstring j25 = jfields_at(env, f, 25);
    jstring j26 = jfields_at(env, f, 26);
    jstring j27 = jfields_at(env, f, 27);
    jstring j28 = jfields_at(env, f, 28);
    jstring j29 = jfields_at(env, f, 29);
    jstring j30 = jfields_at(env, f, 30);
    jstring j31 = jfields_at(env, f, 31);
    jstring j32 = jfields_at(env, f, 32);
    jstring j33 = jfields_at(env, f, 33);
    jstring j34 = jfields_at(env, f, 34);
    jstring j35 = jfields_at(env, f, 35);
    jstring j36 = jfields_at(env, f, 36);
    jstring j37 = jfields_at(env, f, 37);
    jstring j38 = jfields_at(env, f, 38);
    jstring j39 = jfields_at(env, f, 39);
    r->v = version; /* Kotlin field list omits v; explicit by record version */
    uint64_t u = 0;
    int32_t si = 0;
    if (jstr_to_u64(env, j0, &u) != 0) rc = -1; else r->seq = u;
    jstr_copy(env, j1, r->s, sizeof r->s);
    jstr_copy(env, j2, r->ki, sizeof r->ki);
    if (jstr_to_u64(env, j3, &u) == 0) r->wt = u;
    if (jstr_to_u64(env, j4, &u) == 0) r->t = u;
    if (jstr_to_u64(env, j5, &u) == 0) r->dt = u;
    if (jstr_to_u64(env, j6, &u) == 0) { r->sd = u; r->has_sd = 1; }
    if (jstr_to_u64(env, j7, &u) == 0) r->lat = u;
    jstr_copy(env, j8, r->mv, sizeof r->mv);
    jstr_copy(env, j9, r->sf, sizeof r->sf);
    jstr_copy(env, j10, r->fe, sizeof r->fe);
    jstr_copy(env, j11, r->lay, sizeof r->lay);
    jstr_copy(env, j12, r->llay, sizeof r->llay);
    if (r->llay[0]) r->has_llay = 1;
    jstr_copy(env, j13, r->mode, sizeof r->mode);
    jstr_copy(env, j14, r->ok, sizeof r->ok);
    jstr_copy(env, j15, r->cause, sizeof r->cause);
    jstr_copy(env, j16, r->eu, sizeof r->eu);
    if (jstr_to_u64(env, j17, &u) == 0) r->ei = (uint16_t)u;
    jstr_copy(env, j18, r->ep, sizeof r->ep);
    if (jstr_to_u64(env, j19, &u) == 0) r->ew = (uint16_t)u;
    if (jstr_to_u64(env, j20, &u) == 0) r->ed = (uint16_t)u;
    if (jstr_to_u64(env, j21, &u) == 0) r->gm = (uint16_t)u;
    if (jstr_to_u64(env, j22, &u) == 0) r->fm = (uint16_t)u;
    if (jstr_to_i32(env, j23, &si) == 0) r->fq = si;
    if (jstr_to_u64(env, j24, &u) == 0) r->mr = (uint32_t)u;
    if (jstr_to_i32(env, j25, &si) == 0) r->cx = si;
    if (jstr_to_u64(env, j26, &u) == 0) r->ec = (uint32_t)u;
    if (jstr_to_i32(env, j27, &si) == 0) r->kf = si;
    if (jstr_to_u64(env, j28, &u) == 0) r->kr = (uint32_t)u;
    jstr_copy(env, j29, r->kh, sizeof r->kh);
    if (r->kh[0]) r->has_kh = 1;
    if (jstr_to_i32(env, j30, &si) == 0) r->sc = si;
    if (jstr_to_u64(env, j31, &u) == 0) r->rk = (uint8_t)u;
    if (jstr_to_u64(env, j32, &u) == 0) r->on = (uint8_t)u;
    if (jstr_to_u64(env, j33, &u) == 0) r->sid = u;
    if (jstr_to_u64(env, j34, &u) == 0) r->shown = (uint8_t)u;
    jstr_copy(env, j35, r->sh, sizeof r->sh);
    jstr_copy(env, j36, r->th, sizeof r->th);
    jstr_copy(env, j37, r->ph, sizeof r->ph);
    if (r->ph[0]) r->has_ph = 1;
    jstr_copy(env, j38, r->fh, sizeof r->fh);
    if (r->fh[0]) r->has_fh = 1;
    jstr_copy(env, j39, r->oc, sizeof r->oc);
    return rc;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestRound(
        JNIEnv *env, jclass k, jlong handle, jobjectArray records) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return -1;
    if (!records) return 0;
    jsize n = (*env)->GetArrayLength(env, records);
    if (n <= 0) return 0;
    if (n > 64) return -1;
    jclass cls = (*env)->FindClass(env, "org/hunmin/ime/SuggestionRecord");
    if (!cls) return -1;
    jmethodID mid = (*env)->GetMethodID(env, cls, "toIngestFields", "()[Ljava/lang/String;");
    if (!mid) { (*env)->ExceptionClear(env); return -1; }
    hunmin_suggestion_record recs[64];
    memset(recs, 0, sizeof(hunmin_suggestion_record) * (size_t)n);
    int rc = 0;
    for (jsize i = 0; i < n && rc == 0; i++) {
        jobject rec = (*env)->GetObjectArrayElement(env, records, i);
        if (!rec) { rc = -1; break; }
        jobjectArray f = (jobjectArray)(*env)->CallObjectMethod(env, rec, mid);
        if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); rc = -1; break; }
        if (!f) { rc = -1; break; }
        rc = fill_suggestion_v1_fields(env, f, &recs[i], 1);
        (*env)->DeleteLocalRef(env, f);
        (*env)->DeleteLocalRef(env, rec);
    }
    if (rc == 0) {
        JNIEnv *prev = ingest_env_enter(env);
        rc = hunmin_suggestion_ingest_round(h->ing, recs, (int)n);
        ingest_env_leave(prev);
    }
    return (jint)rc;
}

/* FE25 v2 ingest (#482): reads the append-only toIngestFieldsV2 export
 * (unchanged 40 v1 fields + cl/co/ck/cf/cv/mc) and calls the new v2 ingest
 * symbol. Keep nativeSuggestionIngestRound v1-only for old producers. */
JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestRoundV2(
        JNIEnv *env, jclass k, jlong handle, jobjectArray records) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return -1;
    if (!records) return 0;
    jsize n = (*env)->GetArrayLength(env, records);
    if (n <= 0) return 0;
    if (n > 64) return -1;
    jclass cls = (*env)->FindClass(env, "org/hunmin/ime/SuggestionRecord");
    if (!cls) return -1;
    jmethodID mid = (*env)->GetMethodID(env, cls, "toIngestFieldsV2", "()[Ljava/lang/String;");
    if (!mid) { (*env)->ExceptionClear(env); return -1; }
    hunmin_suggestion_record_v2 recs[64];
    memset(recs, 0, sizeof(hunmin_suggestion_record_v2) * (size_t)n);
    int rc = 0;
    for (jsize i = 0; i < n && rc == 0; i++) {
        jobject rec = (*env)->GetObjectArrayElement(env, records, i);
        if (!rec) { rc = -1; break; }
        jobjectArray f = (jobjectArray)(*env)->CallObjectMethod(env, rec, mid);
        if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); rc = -1; break; }
        if (!f) { rc = -1; break; }
        if ((*env)->GetArrayLength(env, f) < 46) {
            (*env)->DeleteLocalRef(env, f);
            (*env)->DeleteLocalRef(env, rec);
            rc = -1;
            break;
        }
        hunmin_suggestion_record_v2 *r2 = &recs[i];
        rc = fill_suggestion_v1_fields(env, f, &r2->v1, 2);
        jstring j40 = jfields_at(env, f, 40);
        jstring j41 = jfields_at(env, f, 41);
        jstring j42 = jfields_at(env, f, 42);
        jstring j43 = jfields_at(env, f, 43);
        jstring j44 = jfields_at(env, f, 44);
        jstring j45 = jfields_at(env, f, 45);
        jstr_copy(env, j40, r2->cl, sizeof r2->cl);
        int32_t si = 0;
        if (jstr_to_i32(env, j41, &si) == 0 && si >= 0 && si <= 1) r2->co = (uint8_t)si;
        else rc = -1;
        jstr_copy(env, j42, r2->ck, sizeof r2->ck);
        si = 0;
        if (jstr_to_i32(env, j43, &si) == 0 && si >= 0 && si <= 255) r2->cf = (uint8_t)si;
        else rc = -1;
        jstr_copy(env, j44, r2->cv, sizeof r2->cv);
        jstr_copy(env, j45, r2->mc, sizeof r2->mc);
        (*env)->DeleteLocalRef(env, f);
        (*env)->DeleteLocalRef(env, rec);
    }
    if (rc == 0) {
        JNIEnv *prev = ingest_env_enter(env);
        rc = hunmin_suggestion_ingest_round_v2(h->ing, recs, (int)n);
        ingest_env_leave(prev);
    }
    return (jint)rc;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestCommit(
        JNIEnv *env, jclass k, jlong handle, jlong now_wall_ms) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return -1;
    JNIEnv *prev = ingest_env_enter(env);
    int rc = hunmin_suggestion_ingest_commit(h->ing, (uint64_t)now_wall_ms);
    ingest_env_leave(prev);
    return (jint)rc;
}

JNIEXPORT jlong JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestConsumedSeq(
        JNIEnv *env, jclass k, jlong handle) {
    (void)env; (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return 0;
    return (jlong)hunmin_suggestion_ingest_consumed_seq(h->ing);
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestFree(
        JNIEnv *env, jclass k, jlong handle) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h) return;
    JNIEnv *prev = ingest_env_enter(env);
    if (h->ing) hunmin_suggestion_ingest_free(h->ing);
    JNIEnv *cur = adapter_env(&h->adapter);
    if (cur && h->adapter.lease_obj) {
        adapter_release_lease_obj(cur, h->adapter.vault, h->adapter.lease_obj);
        h->adapter.lease_obj = NULL;
    }
    memset(h->adapter.lease_buf, 0, sizeof h->adapter.lease_buf);
    if (h->adapter.vault) (*env)->DeleteGlobalRef(env, h->adapter.vault);
    memset(h, 0, sizeof *h);
    free(h);
    ingest_env_leave(prev);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestAttachLayer(
        JNIEnv *env, jclass k, jlong handle, jlong layer) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return -1;
    JNIEnv *prev = ingest_env_enter(env);
    int rc = hunmin_suggestion_ingest_attach_layer(
        h->ing, (hunmin_buffered_preedit *)(intptr_t)layer);
    ingest_env_leave(prev);
    return (jint)rc;
}

JNIEXPORT void JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestDetachLayer(
        JNIEnv *env, jclass k, jlong handle, jlong layer) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return;
    JNIEnv *prev = ingest_env_enter(env);
    hunmin_suggestion_ingest_detach_layer(
        h->ing, (hunmin_buffered_preedit *)(intptr_t)layer);
    ingest_env_leave(prev);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestPrepareLayout(
        JNIEnv *env, jclass k, jlong handle, jstring layout) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing || !layout) return -1;
    char *lay = dup_java_string(env, layout);
    if (!lay) return -1;
    JNIEnv *prev = ingest_env_enter(env);
    int rc = hunmin_suggestion_ingest_prepare_layout(h->ing, lay);
    ingest_env_leave(prev);
    free(lay);
    return (jint)rc;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestLiveKey(
        JNIEnv *env, jclass k, jlong handle, jstring layout, jint key_code) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing || !layout) return -1;
    char *lay = dup_java_string(env, layout);
    if (!lay) return -1;
    JNIEnv *prev = ingest_env_enter(env);
    int rc = hunmin_suggestion_ingest_live_key(h->ing, lay,
                                               (uint16_t)(key_code & 0xFFFF));
    ingest_env_leave(prev);
    free(lay);
    return (jint)rc;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_SuggestionIngestJni_nativeSuggestionIngestFlushState(
        JNIEnv *env, jclass k, jlong handle, jlong now_wall_ms) {
    (void)k;
    jni_ingest_handle *h = (jni_ingest_handle *)(intptr_t)handle;
    if (!h || !h->ing) return -1;
    JNIEnv *prev = ingest_env_enter(env);
    int rc = hunmin_suggestion_ingest_flush(h->ing, (uint64_t)now_wall_ms);
    ingest_env_leave(prev);
    return (jint)rc;
}
#endif /* HUNMIN_SUGGESTION_RECORD */

/* ===================== shared frontend configuration (#498/FE26) ======== */

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConfigOptionCount(
        JNIEnv *env, jclass k) {
    (void)env; (void)k;
    int n = 0;
    (void)hunmin_config_options(&n);
    return (jint)n;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConfigOptionId(
        JNIEnv *env, jclass k, jint index) {
    (void)k;
    const hunmin_cfg_option *o = hunmin_config_by_index(index);
    return str_or_empty(env, o ? o->id : NULL);
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConfigOptionNativeName(
        JNIEnv *env, jclass k, jint index, jint frontend) {
    (void)k;
    const char *n = hunmin_config_native_name(index, (hunmin_cfg_frontend)frontend);
    return str_or_empty(env, n);
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConfigOptionType(
        JNIEnv *env, jclass k, jint index) {
    (void)env; (void)k;
    const hunmin_cfg_option *o = hunmin_config_by_index(index);
    return o ? (jint)o->type : -1;
}

JNIEXPORT jint JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConfigOptionKind(
        JNIEnv *env, jclass k, jint index) {
    (void)env; (void)k;
    const hunmin_cfg_option *o = hunmin_config_by_index(index);
    return o ? (jint)o->kind : -1;
}

JNIEXPORT jboolean JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConfigOptionOffered(
        JNIEnv *env, jclass k, jint index, jint frontend) {
    (void)env; (void)k;
    return hunmin_config_offered(index, (hunmin_cfg_frontend)frontend) ? JNI_TRUE : JNI_FALSE;
}

static int split_list(const char *csv, char *buf, const char **items, int max) {
    if (!csv || !*csv) return 0;
    snprintf(buf, 4096, "%s", csv);
    int n = 0;
    char *p = buf;
    while (p && *p && n < max) {
        char *comma = strchr(p, ',');
        if (comma) *comma = '\0';
        items[n++] = p;
        p = comma ? comma + 1 : NULL;
    }
    return n;
}

static int g_jni_binding_valid = 1;
static int jni_owner_accept(int option_id, int64_t int_value, const char *str_value,
                            void *user) {
    (void)int_value;
    (void)user;
    const hunmin_cfg_option *o = hunmin_config_by_index(option_id);
    if (!o) return 0;
    if (o->type == HUNMIN_CFG_TYPE_KEYLIST) return g_jni_binding_valid;
    if (strcmp(o->id, "toolbar_style") == 0)
        return strcmp(str_value, "one_line") == 0 || strcmp(str_value, "two_line") == 0;
    if (strcmp(o->id, "keypad_delete_unit") == 0)
        return strcmp(str_value, "key") == 0 || strcmp(str_value, "syllable") == 0 ||
               strcmp(str_value, "word") == 0 || strcmp(str_value, "all") == 0;
    return 1;
}

JNIEXPORT jstring JNICALL Java_org_hunmin_ime_HunminNativeBridge_nativeConfigEvaluate(
        JNIEnv *env, jclass k, jint optionId, jint desiredInt, jstring desiredStr,
        jintArray flags, jstring hangulLayouts, jstring latinLayouts,
        jstring resolvedHangul, jstring resolvedLatin, jstring envHangul, jstring envLatin) {
    (void)k;
    jint f[20] = {0};
    if (flags) (*env)->GetIntArrayRegion(env, flags, 0, 20, f);
    g_jni_binding_valid = f[16];
    hunmin_cfg_snapshot snap = {0};
    snap.owner_accept = jni_owner_accept;
    static char hbuf[4096], lbuf[4096];
    static const char *h_items[HUNMIN_CONFIG_MAX_LAYOUTS];
    static const char *l_items[HUNMIN_CONFIG_MAX_LAYOUTS];
    char *h_csv = dup_java_string(env, hangulLayouts);
    char *l_csv = dup_java_string(env, latinLayouts);
    snap.hangul_layout_count = split_list(h_csv ? h_csv : "", hbuf, h_items,
                                          HUNMIN_CONFIG_MAX_LAYOUTS);
    snap.latin_layout_count = split_list(l_csv ? l_csv : "", lbuf, l_items,
                                         HUNMIN_CONFIG_MAX_LAYOUTS);
    snap.hangul_layouts = h_items;
    snap.latin_layouts = l_items;
    char *rh = dup_java_string(env, resolvedHangul);
    char *rl = dup_java_string(env, resolvedLatin);
    char *eh = dup_java_string(env, envHangul);
    char *el = dup_java_string(env, envLatin);
    snap.resolved_hangul = rh;
    snap.resolved_latin = rl;
    snap.env_hangul_layout = eh && *eh ? eh : NULL;
    snap.env_latin_layout = el && *el ? el : NULL;
    snap.autoswitch_data_status = f[0];
    snap.candidate_data_status = f[1];
    snap.candidate_surface_present = f[2];
    snap.selection_key_surface = f[3];
    snap.commit_syllable = f[4];
    snap.voice_capability = f[5];
    snap.record_build = f[6];
    snap.keypad_feature_present = f[7];
    snap.keypad_visible = f[8];
    snap.live_host_state_known = f[9];
    snap.host_state_stale = f[10];
    snap.host_state_disagreement = f[11];
    snap.selection_key_conflict = f[12];
    snap.env_record_override = f[13];
    snap.env_autoswitch = f[14];
    snap.env_override_mask = (uint32_t)f[15];
    snap.layout_data_missing = (snap.hangul_layout_count == 0 ||
                                snap.latin_layout_count == 0) ? 1 : 0;
    char *ds = dup_java_string(env, desiredStr);
    hunmin_cfg_result r;
    (void)hunmin_config_evaluate(optionId, &snap, desiredInt, ds ? ds : "", &r);
    char out[640];
    snprintf(out, sizeof out, "%d\x1f%d\x1f%d\x1f%d\x1f%lld\x1f%s",
             (int)r.status, (int)r.reason, (int)r.note, r.store_writable,
             (long long)r.effective_int, r.effective_str);
    free(h_csv); free(l_csv); free(rh); free(rl); free(eh); free(el); free(ds);
    return (*env)->NewStringUTF(env, out);
}

