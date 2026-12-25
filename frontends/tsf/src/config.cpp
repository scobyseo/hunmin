/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Registry + environment reader/writer for the TSF frontend configuration
 * store (frontends/tsf/src/config.h). Deliberately ctx-free: raw IO only.
 */
#include "config.h"
#include "../../common/candidate/candidate_select_keys.h"
#include "../../common/config/hunmin_config.h"

#include <cstdlib>
#include <stdio.h>
#include <string.h>

static void copyStr(const char *src, char *dst, size_t cap) {
    size_t i = 0;
    for (; i + 1 < cap && src[i]; ++i)
        dst[i] = src[i];
    dst[i] = 0;
}

/* One slot: env first, then the REG_SZ under the store key. Returns 1 when
 * the registry satisfied the slot (the loader's diagnostic count), and never
 * leaves a slot empty — env miss + registry miss = the default. cap is the
 * dst capacity (the slots differ: layout ids 64, the hanja key 32). */
static int loadSlot(HKEY root, const char *envName, const char *regValName, const char *def, char *dst, size_t cap) {
    char envBuf[HUNMIN_TSF_LAYOUT_ID_CAP];
    /* > 0 excludes an empty-valued variable from counting as set: an empty
     * HUNMIN_TSF_* means "no override", the same rule
     * hunmin_ctx_from_module() applies to HUNMIN_DATA_DIR. */
    if (GetEnvironmentVariableA(envName, envBuf, (DWORD)sizeof(envBuf)) > 0 && envBuf[0] != '\0') {
        copyStr(envBuf, dst, cap);
        return 0;
    }
    if (root) {
        HKEY key = nullptr;
        if (RegOpenKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, KEY_READ, &key) == ERROR_SUCCESS) {
            DWORD type = 0;
            BYTE buf[HUNMIN_TSF_LAYOUT_ID_CAP];
            DWORD size = (DWORD)sizeof(buf);
            LONG got = RegQueryValueExA(key, regValName, nullptr, &type, buf, &size);
            RegCloseKey(key);
            /* REG_SZ only, NUL-terminated within the buffer: anything else is
             * treated as absent rather than trusted. */
            if (got == ERROR_SUCCESS && type == REG_SZ && (int)size > 0 && buf[0] != '\0') {
                copyStr((const char *)buf, dst, cap);
                return 1;
            }
        }
    }
    copyStr(def, dst, cap);
    return 0;
}

/* Load the toggle binding list the same way: env wins, then the registry
 * string, then "" (nothing configured). */
static void loadToggleKeys(HKEY root, char *dst) {
    char envBuf[HUNMIN_TSF_TOGGLE_KEYS_CAP];
    if (GetEnvironmentVariableA(HUNMIN_TSF_ENV_TOGGLE_KEYS, envBuf, (DWORD)sizeof(envBuf)) > 0 && envBuf[0] != '\0') {
        copyStr(envBuf, dst, HUNMIN_TSF_TOGGLE_KEYS_CAP);
        return;
    }
    if (root) {
        HKEY key = nullptr;
        if (RegOpenKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, KEY_READ, &key) == ERROR_SUCCESS) {
            DWORD type = 0;
            BYTE buf[HUNMIN_TSF_TOGGLE_KEYS_CAP];
            DWORD size = (DWORD)sizeof(buf);
            LONG got = RegQueryValueExA(key, HUNMIN_TSF_REGVAL_TOGGLE, nullptr, &type, buf, &size);
            RegCloseKey(key);
            if (got == ERROR_SUCCESS && type == REG_SZ && (int)size > 0 && buf[0] != '\0') {
                copyStr((const char *)buf, dst, HUNMIN_TSF_TOGGLE_KEYS_CAP);
                return;
            }
        }
    }
    copyStr("", dst, HUNMIN_TSF_TOGGLE_KEYS_CAP); /* nothing configured: env empty + registry miss */
}

/* The stored special-function modifier overrides (#375): env wins, then the
 * registry string, then "" (nothing stored -> the engine's defaults). A distinct
 * buffer from loadSlot's envBuf, whose 64-byte copy would truncate this slot. */
static int loadSpecialMods(HKEY root, char *dst) {
    char envBuf[HUNMIN_TSF_SPECIAL_MODS_CAP];
    if (GetEnvironmentVariableA(HUNMIN_TSF_ENV_SPECIAL_MODS, envBuf, (DWORD)sizeof(envBuf)) > 0 && envBuf[0] != '\0') {
        copyStr(envBuf, dst, HUNMIN_TSF_SPECIAL_MODS_CAP);
        return 0;
    }
    if (root) {
        HKEY key = nullptr;
        if (RegOpenKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, KEY_READ, &key) == ERROR_SUCCESS) {
            DWORD type = 0;
            BYTE buf[HUNMIN_TSF_SPECIAL_MODS_CAP];
            DWORD size = (DWORD)sizeof(buf);
            LONG got = RegQueryValueExA(key, HUNMIN_TSF_REGVAL_SPECIAL_MODS, nullptr, &type, buf, &size);
            RegCloseKey(key);
            if (got == ERROR_SUCCESS && type == REG_SZ && (int)size > 0 && buf[0] != '\0') {
                copyStr((const char *)buf, dst, HUNMIN_TSF_SPECIAL_MODS_CAP);
                return 1;
            }
        }
    }
    copyStr("", dst, HUNMIN_TSF_SPECIAL_MODS_CAP);
    return 0;
}

/* #308 canonical candidate selection-key list: dedicated cap/loader like
 * loadSpecialMods, never loadSlot's 64-byte layout buffer. Precedence is
 * non-empty env > non-empty registry value > default; empty values fall
 * through; invalid/over-cap values fail closed to default with a log line. */
static int loadCandidateSelectKeys(HKEY root, char *dst) {
    char envBuf[HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP];
    DWORD envn = GetEnvironmentVariableA(HUNMIN_TSF_ENV_CANDIDATE_SELECT_KEYS,
                                         envBuf, (DWORD)sizeof envBuf);
    if (envn > 0) {
        if (envn >= sizeof envBuf) {
            fprintf(stderr, "hunmin-tsf: %s over cap; using default\n",
                    HUNMIN_TSF_ENV_CANDIDATE_SELECT_KEYS);
            copyStr(HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT, dst,
                    HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP);
            return 0;
        }
        if (envBuf[0] != '\0') {
            if (hunmin_candidate_select_keys_valid(envBuf)) {
                copyStr(envBuf, dst, HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP);
                return 0; /* env is not a registry-sourced slot */
            }
            fprintf(stderr, "hunmin-tsf: invalid %s env value; using default\n",
                    HUNMIN_TSF_ENV_CANDIDATE_SELECT_KEYS);
            copyStr(HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT, dst,
                    HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP);
            return 0;
        }
    }
    if (root) {
        HKEY key = nullptr;
        if (RegOpenKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, KEY_READ, &key) ==
            ERROR_SUCCESS) {
            DWORD type = 0;
            BYTE buf[HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP];
            DWORD size = (DWORD)sizeof buf;
            LONG got = RegQueryValueExA(key, HUNMIN_TSF_REGVAL_CANDIDATE_SELECT_KEYS,
                                        nullptr, &type, buf, &size);
            RegCloseKey(key);
            if (got == ERROR_MORE_DATA) {
                fprintf(stderr, "hunmin-tsf: CandidateSelectKeys over cap; using default\n");
                copyStr(HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT, dst,
                        HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP);
                return 0;
            }
            if (got == ERROR_SUCCESS && type == REG_SZ && size > 0) {
                if (buf[size - 1] != 0 || memchr(buf, 0, size) != buf + size - 1) {
                    fprintf(stderr, "hunmin-tsf: CandidateSelectKeys not NUL-terminated; using default\n");
                    copyStr(HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT, dst,
                            HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP);
                    return 0;
                }
                const char *text = (const char *)buf;
                if (text[0] != '\0') {
                    if (strlen(text) > HUNMIN_CANDIDATE_SELECT_KEYS_MAX ||
                        !hunmin_candidate_select_keys_valid(text)) {
                        fprintf(stderr, "hunmin-tsf: invalid CandidateSelectKeys registry value; using default\n");
                        copyStr(HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT, dst,
                                HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP);
                        return 0;
                    }
                    copyStr(text, dst, HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP);
                    return 1;
                }
                /* empty registry value restores default */
            }
        }
    }
    copyStr(HUNMIN_TSF_CANDIDATE_SELECT_KEYS_DEFAULT, dst,
            HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP);
    return 0;
}

/* A flag slot: the same env -> registry -> default chain, parsed as "1" = on.
 * Anything else (absent, empty, a typo) means OFF, which is the B3 default and
 * the fail-closed direction: a corrupted store must not enable a feature nobody
 * asked for. */
static int loadFlag(HKEY root, const char *envName, const char *regValName) {
    char buf[4];
    loadSlot(root, envName, regValName, "0", buf, sizeof buf);
    return strcmp(buf, "1") == 0 ? 1 : 0;
}

/* #498/FE26: one stored integer row in TSF12 order env -> registry -> default. */
static int loadIntSlot(HKEY root, const char *envName, const char *regName,
                       int def, int lo, int hi, int *envUsed) {
    if (envUsed) *envUsed = 0;
    char buf[64];
    DWORD n = envName ? GetEnvironmentVariableA(envName, buf, (DWORD)sizeof buf) : 0;
    if (n > 0 && n < sizeof buf && buf[0] != '\0') {
        if (envUsed) *envUsed = 1;
        char *end = nullptr;
        errno = 0;
        long v = strtol(buf, &end, 10);
        if (errno == 0 && end && *end == '\0' && v >= lo && v <= hi)
            return (int)v;
        fprintf(stderr, "hunmin-tsf: invalid %s=%s; using default %d\n", envName, buf, def);
        return def;
    }
    if (root) {
        HKEY key = nullptr;
        if (RegOpenKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, KEY_READ, &key) == ERROR_SUCCESS) {
            DWORD type = 0;
            BYTE data[64];
            DWORD size = (DWORD)sizeof data;
            LONG got = RegQueryValueExA(key, regName, nullptr, &type, data, &size);
            RegCloseKey(key);
            if (got == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(DWORD)) {
                DWORD v = *(const DWORD *)data;
                if ((long)v >= lo && (long)v <= hi) return (int)v;
                return def;
            }
            if (got == ERROR_SUCCESS && type == REG_SZ && size > 0 &&
                ((const char *)data)[0] != '\0') {
                char *end = nullptr;
                errno = 0;
                long v = strtol((const char *)data, &end, 10);
                if (errno == 0 && end && *end == '\0' && v >= lo && v <= hi)
                    return (int)v;
                return def;
            }
        }
    }
    return def;
}

static unsigned loadRevision(HKEY root) {
    if (!root) return 0;
    HKEY key = nullptr;
    if (RegOpenKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return 0;
    DWORD type = 0, v = 0, size = sizeof v;
    LONG got = RegQueryValueExA(key, HUNMIN_TSF_REGVAL_CONFIG_REVISION, nullptr, &type,
                                (BYTE *)&v, &size);
    RegCloseKey(key);
    if (got == ERROR_SUCCESS && type == REG_DWORD && size == sizeof v) return (unsigned)v;
    return 0;
}

struct ConfigWriteLock {
    HANDLE mutex = nullptr;
    bool held = false;
    ConfigWriteLock() {
        mutex = CreateMutexA(nullptr, FALSE, "Local\\HunminTsfConfigWrite");
        if (mutex) {
            DWORD r = WaitForSingleObject(mutex, 5000);
            held = (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED);
        }
    }
    ~ConfigWriteLock() {
        if (mutex) {
            if (held) ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
    }
};

struct RegUndo {
    char name[64];
    int existed;
    DWORD type;
    BYTE data[320];
    DWORD size;
};

static void trackUndo(HKEY key, const char *name, RegUndo *undo, int *count) {
    if (*count >= 32) return;
    RegUndo *u = &undo[(*count)++];
    snprintf(u->name, sizeof u->name, "%s", name);
    u->type = 0;
    u->size = sizeof u->data;
    u->existed = (RegQueryValueExA(key, name, nullptr, &u->type, u->data, &u->size) ==
                  ERROR_SUCCESS) ? 1 : 0;
    if (!u->existed) u->size = 0;
}

static void rollbackUndo(HKEY key, RegUndo *undo, int count) {
    for (int i = count - 1; i >= 0; --i) {
        if (undo[i].existed)
            RegSetValueExA(key, undo[i].name, 0, undo[i].type, undo[i].data, undo[i].size);
        else
            RegDeleteValueA(key, undo[i].name);
    }
}

static bool writeStringTracked(HKEY key, const char *name, const char *value,
                               RegUndo *undo, int *undoCount) {
    trackUndo(key, name, undo, undoCount);
    return RegSetValueExA(key, name, 0, REG_SZ, (const BYTE *)value,
                          (DWORD)strlen(value) + 1) == ERROR_SUCCESS;
}

static bool writeDwordTracked(HKEY key, const char *name, DWORD value,
                              RegUndo *undo, int *undoCount) {
    trackUndo(key, name, undo, undoCount);
    return RegSetValueExA(key, name, 0, REG_DWORD, (const BYTE *)&value,
                          sizeof value) == ERROR_SUCCESS;
}

static bool bumpRevisionTracked(HKEY key, DWORD newRev, RegUndo *undo, int *undoCount) {
    return writeDwordTracked(key, HUNMIN_TSF_REGVAL_CONFIG_REVISION, newRev, undo, undoCount);
}

extern "C" int hunmin_tsf_config_load(HKEY root, HunminTsfConfig *out) {
    if (!out)
        return 0;
    /* The fcitx5 defaults (frontends/fcitx5/src/config.h): hangul sin3-p2,
     * latin us-qwerty. Cross-frontend consistency beats a Windows-local
     * choice; the settings dialog lists every data dir layout anyway. */
    int fromReg = loadSlot(root, HUNMIN_TSF_ENV_HANGUL_LAYOUT, HUNMIN_TSF_REGVAL_HANGUL, "sin3-p2", out->hangulLayout, HUNMIN_TSF_LAYOUT_ID_CAP);
    fromReg += loadSlot(root, HUNMIN_TSF_ENV_LATIN_LAYOUT, HUNMIN_TSF_REGVAL_LATIN, "us-qwerty", out->latinLayout, HUNMIN_TSF_LAYOUT_ID_CAP);
    loadToggleKeys(root, out->toggleKeys);
    /* The candidate key (issue #67): the physical Hanja key (VK_HANJA = 0x19
     * = decimal 25, bare) is the default, the same platform-alternate rule
     * the toggle binding carries. */
    fromReg += loadSlot(root, HUNMIN_TSF_ENV_HANJA_KEY, HUNMIN_TSF_REGVAL_HANJAKEY, "v1:25:0", out->hanjaKey, HUNMIN_TSF_HANJA_KEY_CAP);
    /* The commit unit (issue #128). Default "word": TSF's native composition
     * shows the whole word, so that is the unit its preedit already displays.
     * Both units exist in the shared layer and produce the same text. */
    fromReg += loadSlot(root, HUNMIN_TSF_ENV_COMMIT_UNIT, HUNMIN_TSF_REGVAL_COMMITUNIT, "word", out->commitUnit,
                        HUNMIN_TSF_COMMIT_UNIT_CAP);
    /* Anything but the literal "syllable" means the buffered word -- a typo in
     * the registry must not silently change the unit. */
    if (strcmp(out->commitUnit, "syllable") != 0)
        snprintf(out->commitUnit, HUNMIN_TSF_COMMIT_UNIT_CAP, "%s", "word");
    /* The stored function->modifier overrides (#375), applied onto the layer at
     * rebuild so the key hook and the dialog read the same bound chord. */
    fromReg += loadSpecialMods(root, out->specialMods);
    /* #308 candidate selection keys (dedicated cap/loader). */
    fromReg += loadCandidateSelectKeys(root, out->candidateSelectKeys);
    /* ReqMode13's ON/OFF (issue #175), written by the settings dialog and read
     * once per Activate/Apply. OFF unless the store says "1" (B3). */
    out->autoswitch = loadFlag(root, HUNMIN_TSF_ENV_AUTOSWITCH, HUNMIN_TSF_REGVAL_AUTOSWITCH);
    /* #498/FE26: extended candidate/suggestion rows in the same TSF12 order.
     * Defaults match the existing effective values; candidate_max 0 means the
     * row is absent and the shared legacy fallback resolves it. */
    int envFlag = 0;
    uint32_t mask = 0;
    out->candidateShownMax = loadIntSlot(root, HUNMIN_TSF_ENV_CANDIDATE_DISPLAY_MAX,
                                         HUNMIN_TSF_REGVAL_CANDIDATE_SHOWN_MAX, 2, 1, 8, &envFlag);
    if (envFlag) mask |= 1u << HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX;
    out->candidateListMax = loadIntSlot(root, HUNMIN_TSF_ENV_CANDIDATE_LIST_MAX,
                                        HUNMIN_TSF_REGVAL_CANDIDATE_LIST_MAX, 0, 0, 16, &envFlag);
    if (envFlag) mask |= 1u << HUNMIN_CFG_OPT_CANDIDATE_MAX;
    int hideExact = loadIntSlot(root, HUNMIN_TSF_ENV_CANDIDATE_HIDE_EXACT,
                                HUNMIN_TSF_REGVAL_CANDIDATE_SHOW_EXACT, 1, 0, 1, &envFlag);
    if (envFlag) {
        /* env HIDE_EXACT is the inverse of the stored candidate_show_exact. */
        out->candidateShowExact = hideExact ? 0 : 1;
        mask |= 1u << HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT;
    } else {
        out->candidateShowExact = loadIntSlot(root, nullptr,
            HUNMIN_TSF_REGVAL_CANDIDATE_SHOW_EXACT, 0, 0, 1, nullptr);
    }
    out->candidateMinMarginMilli = loadIntSlot(root, HUNMIN_TSF_ENV_CANDIDATE_MIN_MARGIN,
        HUNMIN_TSF_REGVAL_CANDIDATE_MIN_MARGIN, 0, 0, 2000000000, &envFlag);
    if (envFlag) mask |= 1u << HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI;
    out->candidateGuardDist0 = loadIntSlot(root, HUNMIN_TSF_ENV_CANDIDATE_GUARD_DIST0,
        HUNMIN_TSF_REGVAL_CANDIDATE_GUARD_DIST0, 1, 0, 1, &envFlag);
    if (envFlag) mask |= 1u << HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0;
    out->candidateGuardSuppressValid = loadIntSlot(root, HUNMIN_TSF_ENV_CANDIDATE_GUARD_SUPPRESS,
        HUNMIN_TSF_REGVAL_CANDIDATE_GUARD_SUPPRESS, 0, 0, 1, &envFlag);
    if (envFlag) mask |= 1u << HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID;
    out->candidateEditRadius = loadIntSlot(root, HUNMIN_TSF_ENV_CANDIDATE_EDIT_RADIUS,
        HUNMIN_TSF_REGVAL_CANDIDATE_EDIT_RADIUS, 1, 0, 1, &envFlag);
    if (envFlag) mask |= 1u << HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS;
    /* Required-size probe: small stack buffers missed any real value longer
     * than 7 chars (e.g. F1,F2,,,,,,, layouts, special-mod lists). */
    auto envPresent = [](const char *name) -> bool {
        const DWORD need = GetEnvironmentVariableA(name, nullptr, 0);
        return need > 1; /* includes the terminating NUL; 1 is an empty value */
    };
    if (envPresent(HUNMIN_TSF_ENV_CANDIDATE_SELECT_KEYS))
        mask |= 1u << HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS;
    out->suggestionRecord = loadIntSlot(root, HUNMIN_TSF_ENV_SUGGESTION_RECORD,
        HUNMIN_TSF_REGVAL_SUGGESTION_RECORD, 0, 0, 1, &envFlag);
    if (envFlag) mask |= 1u << HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED;
    out->suggestionResetNonce = 0;
    if (root) {
        HKEY key = nullptr;
        if (RegOpenKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, KEY_READ, &key) == ERROR_SUCCESS) {
            DWORD type = 0, v = 0, size = sizeof v;
            if (RegQueryValueExA(key, HUNMIN_TSF_REGVAL_SUGGESTION_RESET, nullptr,
                                 &type, (BYTE *)&v, &size) == ERROR_SUCCESS &&
                type == REG_DWORD && size == sizeof v)
                out->suggestionResetNonce = (unsigned)v;
            RegCloseKey(key);
        }
    }
    out->envRecordOverride = -1;
    if (envPresent("HUNMIN_SUGGESTION_ENABLED")) {
        char envBuf[64];
        DWORD en = GetEnvironmentVariableA("HUNMIN_SUGGESTION_ENABLED", envBuf,
                                           (DWORD)sizeof envBuf);
        if (en > 0 && en < sizeof envBuf && envBuf[0] != '\0') {
            out->envRecordOverride = strcmp(envBuf, "0") == 0 ? 0 : 1;
            mask |= 1u << HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED;
        } else {
            out->envRecordOverride = 1;
            mask |= 1u << HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED;
        }
    }
    /* Existing TSF12 env overrides reported by read-back. */
    auto setMaskIfEnv = [&](const char *name, int opt) {
        if (envPresent(name)) mask |= 1u << opt;
    };
    setMaskIfEnv(HUNMIN_TSF_ENV_HANGUL_LAYOUT, HUNMIN_CFG_OPT_HANGUL_LAYOUT);
    setMaskIfEnv(HUNMIN_TSF_ENV_LATIN_LAYOUT, HUNMIN_CFG_OPT_LATIN_LAYOUT);
    setMaskIfEnv(HUNMIN_TSF_ENV_COMMIT_UNIT, HUNMIN_CFG_OPT_COMMIT_UNIT);
    setMaskIfEnv(HUNMIN_TSF_ENV_AUTOSWITCH, HUNMIN_CFG_OPT_AUTOSWITCH);
    setMaskIfEnv(HUNMIN_TSF_ENV_TOGGLE_KEYS, HUNMIN_CFG_OPT_LANGUAGE_KEYS);
    setMaskIfEnv(HUNMIN_TSF_ENV_HANJA_KEY, HUNMIN_CFG_OPT_HANJA_KEY);
    setMaskIfEnv(HUNMIN_TSF_ENV_SPECIAL_MODS, HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD);
    setMaskIfEnv(HUNMIN_TSF_ENV_SPECIAL_MODS, HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD);
    out->envOverrideMask = mask;
    out->configRevision = loadRevision(root);
    out->extended = 1;
    return fromReg;
}

extern "C" int hunmin_tsf_user_dict_path(char *out, size_t cap) {
    if (!out || cap < 2) return 0;
    out[0] = 0;
    char overridePath[1024];
    DWORD n = GetEnvironmentVariableA(HUNMIN_TSF_ENV_USER_DICT, overridePath, (DWORD)sizeof overridePath);
    if (n > 0 && n < sizeof overridePath && overridePath[0]) {
        copyStr(overridePath, out, cap);
        return 1;
    }
    char appdata[1024];
    n = GetEnvironmentVariableA("APPDATA", appdata, (DWORD)sizeof appdata);
    if (n == 0 || n >= sizeof appdata || !appdata[0]) return 0;
    int wrote = snprintf(out, cap, "%s\\hunmin\\user-words.txt", appdata);
    return (wrote > 0 && (size_t)wrote < cap) ? 1 : 0;
}

extern "C" BOOL hunmin_tsf_config_save(HKEY root, const HunminTsfConfig *cfg) {
    if (!root || !cfg)
        return FALSE;
    if (memchr(cfg->hangulLayout, '\0', HUNMIN_TSF_LAYOUT_ID_CAP) == nullptr || memchr(cfg->latinLayout, '\0', HUNMIN_TSF_LAYOUT_ID_CAP) == nullptr ||
        memchr(cfg->toggleKeys, '\0', HUNMIN_TSF_TOGGLE_KEYS_CAP) == nullptr || memchr(cfg->hanjaKey, '\0', HUNMIN_TSF_HANJA_KEY_CAP) == nullptr ||
        memchr(cfg->commitUnit, '\0', HUNMIN_TSF_COMMIT_UNIT_CAP) == nullptr ||
        memchr(cfg->specialMods, '\0', HUNMIN_TSF_SPECIAL_MODS_CAP) == nullptr ||
        memchr(cfg->candidateSelectKeys, '\0', HUNMIN_TSF_CANDIDATE_SELECT_KEYS_CAP) == nullptr)
        return FALSE; /* unterminated field: reject, never truncate */
    /* #308: empty restores default, otherwise canonical grammar and 103-char
     * cap must hold; reject rather than truncate. */
    {
        const size_t n = strlen(cfg->candidateSelectKeys);
        if (n > HUNMIN_CANDIDATE_SELECT_KEYS_MAX ||
            (n > 0 && !hunmin_candidate_select_keys_valid(cfg->candidateSelectKeys)))
            return FALSE;
    }
    ConfigWriteLock lock;
    if (!lock.held)
        return FALSE;
    HKEY key = nullptr;
    if (RegCreateKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, nullptr, 0,
                        KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return FALSE;
    RegUndo undo[32] = {};
    int undoCount = 0;
    const unsigned prevRev = loadRevision(root);
    const char *autoswitchText = cfg->autoswitch ? "1" : "0";
    struct {
        const char *name;
        const char *value;
    } vals[8] = {{HUNMIN_TSF_REGVAL_HANGUL, cfg->hangulLayout},
                 {HUNMIN_TSF_REGVAL_LATIN, cfg->latinLayout},
                 {HUNMIN_TSF_REGVAL_TOGGLE, cfg->toggleKeys},
                 {HUNMIN_TSF_REGVAL_HANJAKEY, cfg->hanjaKey},
                 {HUNMIN_TSF_REGVAL_COMMITUNIT, cfg->commitUnit},
                 {HUNMIN_TSF_REGVAL_AUTOSWITCH, autoswitchText},
                 {HUNMIN_TSF_REGVAL_SPECIAL_MODS, cfg->specialMods},
                 {HUNMIN_TSF_REGVAL_CANDIDATE_SELECT_KEYS, cfg->candidateSelectKeys}};
    bool ok = true;
    for (int i = 0; i < 8 && ok; ++i)
        ok = writeStringTracked(key, vals[i].name, vals[i].value, undo, &undoCount) && ok;
    if (ok && cfg->extended) {
        char num[32];
        auto clamp = [](int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); };
        snprintf(num, sizeof num, "%d", clamp(cfg->candidateShownMax, 1, 8));
        ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_CANDIDATE_SHOWN_MAX, num, undo, &undoCount) && ok;
        if (ok) {
            int lm = clamp(cfg->candidateListMax, 0, 16);
            if (lm == 0) {
                trackUndo(key, HUNMIN_TSF_REGVAL_CANDIDATE_LIST_MAX, undo, &undoCount);
                RegDeleteValueA(key, HUNMIN_TSF_REGVAL_CANDIDATE_LIST_MAX);
            } else {
                snprintf(num, sizeof num, "%d", lm);
                ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_CANDIDATE_LIST_MAX, num, undo, &undoCount) && ok;
            }
        }
        if (ok) {
            snprintf(num, sizeof num, "%d", clamp(cfg->candidateShowExact, 0, 1));
            ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_CANDIDATE_SHOW_EXACT, num, undo, &undoCount) && ok;
        }
        if (ok) {
            int mm = cfg->candidateMinMarginMilli < 0 ? 0 : cfg->candidateMinMarginMilli;
            if (mm > 2000000000) mm = 2000000000;
            snprintf(num, sizeof num, "%d", mm);
            ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_CANDIDATE_MIN_MARGIN, num, undo, &undoCount) && ok;
        }
        if (ok) {
            snprintf(num, sizeof num, "%d", clamp(cfg->candidateGuardDist0, 0, 1));
            ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_CANDIDATE_GUARD_DIST0, num, undo, &undoCount) && ok;
        }
        if (ok) {
            snprintf(num, sizeof num, "%d", clamp(cfg->candidateGuardSuppressValid, 0, 1));
            ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_CANDIDATE_GUARD_SUPPRESS, num, undo, &undoCount) && ok;
        }
        if (ok) {
            snprintf(num, sizeof num, "%d", clamp(cfg->candidateEditRadius, 0, 1));
            ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_CANDIDATE_EDIT_RADIUS, num, undo, &undoCount) && ok;
        }
        if (ok) {
            snprintf(num, sizeof num, "%d", clamp(cfg->suggestionRecord, 0, 1));
            ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_SUGGESTION_RECORD, num, undo, &undoCount) && ok;
        }
        if (ok)
            ok = writeDwordTracked(key, HUNMIN_TSF_REGVAL_SUGGESTION_RESET,
                                   (DWORD)cfg->suggestionResetNonce, undo, &undoCount) && ok;
    }
    /* ConfigRevision is the commit marker: written last, bumped only on success. */
    if (ok)
        ok = bumpRevisionTracked(key, (DWORD)(prevRev + 1), undo, &undoCount) && ok;
    if (!ok) {
        rollbackUndo(key, undo, undoCount);
        RegCloseKey(key);
        return FALSE;
    }
    RegCloseKey(key);
    return TRUE;
}

extern "C" BOOL hunmin_tsf_config_save_owner_string(HKEY root, const char *regValName,
                                                     const char *value) {
    if (!root || !regValName || !value)
        return FALSE;
    if (strlen(value) >= 256)
        return FALSE;
    ConfigWriteLock lock;
    if (!lock.held)
        return FALSE;
    HKEY key = nullptr;
    if (RegCreateKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, nullptr, 0,
                        KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return FALSE;
    RegUndo undo[4] = {};
    int undoCount = 0;
    const unsigned prevRev = loadRevision(root);
    bool ok = writeStringTracked(key, regValName, value, undo, &undoCount);
    if (ok)
        ok = bumpRevisionTracked(key, (DWORD)(prevRev + 1), undo, &undoCount) && ok;
    if (!ok) {
        rollbackUndo(key, undo, undoCount);
        RegCloseKey(key);
        return FALSE;
    }
    RegCloseKey(key);
    return TRUE;
}

extern "C" BOOL hunmin_tsf_config_save_merge(HKEY root, const HunminTsfConfig *base,
                                             const HunminTsfConfig *want) {
    if (!root || !base || !want) return FALSE;
    ConfigWriteLock lock;
    if (!lock.held) return FALSE;
    HKEY key = nullptr;
    if (RegCreateKeyExA(root, HUNMIN_TSF_CONFIG_ROOT_RELPATH, 0, nullptr, 0,
                        KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return FALSE;
    RegUndo undo[32] = {};
    int undoCount = 0;
    const unsigned prevRev = loadRevision(root);
    bool ok = true;
    auto writeStrIfChanged = [&](const char *name, const char *before, const char *after) {
        if (!ok || strcmp(before, after) == 0) return;
        ok = writeStringTracked(key, name, after, undo, &undoCount) && ok;
    };
    auto writeIntIfChanged = [&](const char *name, int before, int after, int lo, int hi) {
        if (!ok || before == after) return;
        int v = after < lo ? lo : (after > hi ? hi : after);
        char num[32];
        snprintf(num, sizeof num, "%d", v);
        ok = writeStringTracked(key, name, num, undo, &undoCount) && ok;
    };
    writeStrIfChanged(HUNMIN_TSF_REGVAL_HANGUL, base->hangulLayout, want->hangulLayout);
    writeStrIfChanged(HUNMIN_TSF_REGVAL_LATIN, base->latinLayout, want->latinLayout);
    writeStrIfChanged(HUNMIN_TSF_REGVAL_TOGGLE, base->toggleKeys, want->toggleKeys);
    writeStrIfChanged(HUNMIN_TSF_REGVAL_HANJAKEY, base->hanjaKey, want->hanjaKey);
    writeStrIfChanged(HUNMIN_TSF_REGVAL_COMMITUNIT, base->commitUnit, want->commitUnit);
    if (ok && base->autoswitch != want->autoswitch)
        ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_AUTOSWITCH,
                                want->autoswitch ? "1" : "0", undo, &undoCount) && ok;
    writeStrIfChanged(HUNMIN_TSF_REGVAL_SPECIAL_MODS, base->specialMods, want->specialMods);
    writeStrIfChanged(HUNMIN_TSF_REGVAL_CANDIDATE_SELECT_KEYS,
                      base->candidateSelectKeys, want->candidateSelectKeys);
    writeIntIfChanged(HUNMIN_TSF_REGVAL_CANDIDATE_SHOWN_MAX,
                      base->candidateShownMax, want->candidateShownMax, 1, 8);
    if (ok && base->candidateListMax != want->candidateListMax) {
        int lm = want->candidateListMax < 0 ? 0 : (want->candidateListMax > 16 ? 16 : want->candidateListMax);
        if (lm == 0) {
            trackUndo(key, HUNMIN_TSF_REGVAL_CANDIDATE_LIST_MAX, undo, &undoCount);
            RegDeleteValueA(key, HUNMIN_TSF_REGVAL_CANDIDATE_LIST_MAX);
        } else {
            char num[32];
            snprintf(num, sizeof num, "%d", lm);
            ok = writeStringTracked(key, HUNMIN_TSF_REGVAL_CANDIDATE_LIST_MAX, num, undo, &undoCount) && ok;
        }
    }
    writeIntIfChanged(HUNMIN_TSF_REGVAL_CANDIDATE_SHOW_EXACT,
                      base->candidateShowExact, want->candidateShowExact, 0, 1);
    writeIntIfChanged(HUNMIN_TSF_REGVAL_CANDIDATE_MIN_MARGIN,
                      base->candidateMinMarginMilli, want->candidateMinMarginMilli, 0, 2000000000);
    writeIntIfChanged(HUNMIN_TSF_REGVAL_CANDIDATE_GUARD_DIST0,
                      base->candidateGuardDist0, want->candidateGuardDist0, 0, 1);
    writeIntIfChanged(HUNMIN_TSF_REGVAL_CANDIDATE_GUARD_SUPPRESS,
                      base->candidateGuardSuppressValid, want->candidateGuardSuppressValid, 0, 1);
    writeIntIfChanged(HUNMIN_TSF_REGVAL_CANDIDATE_EDIT_RADIUS,
                      base->candidateEditRadius, want->candidateEditRadius, 0, 1);
    writeIntIfChanged(HUNMIN_TSF_REGVAL_SUGGESTION_RECORD,
                      base->suggestionRecord, want->suggestionRecord, 0, 1);
    if (ok && base->suggestionResetNonce != want->suggestionResetNonce)
        ok = writeDwordTracked(key, HUNMIN_TSF_REGVAL_SUGGESTION_RESET,
                               (DWORD)want->suggestionResetNonce, undo, &undoCount) && ok;
    if (ok)
        ok = bumpRevisionTracked(key, (DWORD)(prevRev + 1), undo, &undoCount) && ok;
    if (!ok) {
        rollbackUndo(key, undo, undoCount);
        RegCloseKey(key);
        return FALSE;
    }
    RegCloseKey(key);
    return TRUE;
}

extern "C" unsigned hunmin_tsf_config_revision(HKEY root) { return loadRevision(root); }
