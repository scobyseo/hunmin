/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * configchannel.cpp - TSF registry HostState publisher/reader (issue #498).
 */
#include "configchannel.h"

#include "keybinding.h"
#include "../../common/candidate/candidate_select_keys.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

const char *kHostStateRoot = "Software\\Hunmin\\TSF\\HostState";

long long FileTimeToUnixMs(const FILETIME &ft) {
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    const unsigned long long ticks = u.QuadPart;
    if (ticks < 116444736000000000ULL) return 0;
    return (long long)((ticks - 116444736000000000ULL) / 10000ULL);
}

long long ProcessStartUnixMs(HANDLE proc) {
    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    if (!GetProcessTimes(proc, &created, &exited, &kernel, &user))
        return 0;
    return FileTimeToUnixMs(created);
}

long long CurrentProcessStartUnixMs() {
    return ProcessStartUnixMs(GetCurrentProcess());
}

long long NowUnixMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return FileTimeToUnixMs(ft);
}

bool WriteString(HKEY key, const char *name, const char *value) {
    return RegSetValueExA(key, name, 0, REG_SZ, (const BYTE *)value,
                          (DWORD)strlen(value) + 1) == ERROR_SUCCESS;
}

bool WriteDword(HKEY key, const char *name, DWORD value) {
    return RegSetValueExA(key, name, 0, REG_DWORD, (const BYTE *)&value,
                          sizeof value) == ERROR_SUCCESS;
}

bool WriteQword(HKEY key, const char *name, unsigned long long value) {
    return RegSetValueExA(key, name, 0, REG_QWORD, (const BYTE *)&value,
                          sizeof value) == ERROR_SUCCESS;
}

bool ReadDword(HKEY key, const char *name, DWORD *out) {
    DWORD type = 0, size = sizeof(DWORD), v = 0;
    if (RegQueryValueExA(key, name, nullptr, &type, (BYTE *)&v, &size) != ERROR_SUCCESS)
        return false;
    if (type != REG_DWORD || size != sizeof(DWORD)) return false;
    *out = v;
    return true;
}

bool ReadQword(HKEY key, const char *name, unsigned long long *out) {
    DWORD type = 0, size = sizeof(unsigned long long);
    unsigned long long v = 0;
    if (RegQueryValueExA(key, name, nullptr, &type, (BYTE *)&v, &size) != ERROR_SUCCESS)
        return false;
    if (type != REG_QWORD || size != sizeof(unsigned long long)) return false;
    *out = v;
    return true;
}

bool ReadString(HKEY key, const char *name, char *out, size_t cap) {
    if (!out || cap < 2) return false;
    DWORD type = 0, size = (DWORD)cap;
    if (RegQueryValueExA(key, name, nullptr, &type, (BYTE *)out, &size) != ERROR_SUCCESS)
        return false;
    if (type != REG_SZ || size == 0 || size > cap) return false;
    /* Registry data must be NUL-terminated inside the returned size. */
    if (out[size - 1] != '\0') return false;
    out[cap - 1] = '\0';
    return true;
}

const char *ModsName(unsigned mods) {
    if (mods == HUNMIN_MOD_CTRL) return "ctrl";
    if (mods == HUNMIN_MOD_ALT) return "alt";
    if (mods == HUNMIN_MOD_SHIFT) return "shift";
    if (mods == (HUNMIN_MOD_CTRL | HUNMIN_MOD_ALT)) return "ctrl+alt";
    if (mods == HUNMIN_MOD_GUI) return "super";
    return "";
}

std::string SpecialModName(const char *specialMods, int fn) {
    if (!specialMods || !*specialMods) return "";
    const char *p = specialMods;
    while (*p) {
        const char *end = strchr(p, ';');
        const size_t len = end ? (size_t)(end - p) : strlen(p);
        char entry[64];
        if (len < sizeof entry) {
            memcpy(entry, p, len);
            entry[len] = '\0';
            unsigned f = 0, m = 0;
            if (sscanf(entry, "v1:%u:%u", &f, &m) == 2 && (int)f == fn)
                return ModsName(m);
        }
        if (!end) break;
        p = end + 1;
    }
    return "";
}

/* Convert TSF v1:<vk>:<mods> bindings to the shared candidate-codec key
 * representation (named F1..F12 = 0x100+id, printable US base, shift 0/1). */
int v1_to_canonical(const char *list, int *keys, int *shifts, int cap) {
    if (!list || !*list) return 0;
    HunminKeyCombo combos[16];
    const int n = hunmin_tsf_keybindings_parse(list, combos, 16);
    int out = 0;
    for (int i = 0; i < n && out < cap; ++i) {
        const unsigned vk = combos[i].vk;
        const unsigned mods = combos[i].mods;
        if (mods & ~HUNMIN_TSF_KEYMOD_SHIFT) continue; /* chords with Ctrl/Alt are not selection keys */
        const int shift = (mods & HUNMIN_TSF_KEYMOD_SHIFT) ? 1 : 0;
        if (vk >= 0x70 && vk <= 0x7B) { /* VK_F1..VK_F12 */
            keys[out] = HUNMIN_CANDIDATE_SELECT_NAMED_BASE + (int)HUNMIN_KEY_F1 +
                        (int)(vk - 0x70);
            shifts[out++] = shift;
        } else if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || vk == 0x20) {
            keys[out] = (int)(vk >= 'A' && vk <= 'Z' ? vk + ('a' - 'A') : vk);
            shifts[out++] = shift;
        } else {
            int base = 0;
            switch (vk) {
            case 0xBA: base = ';'; break;
            case 0xBB: base = '='; break;
            case 0xBC: base = ','; break;
            case 0xBD: base = '-'; break;
            case 0xBE: base = '.'; break;
            case 0xBF: base = '/'; break;
            case 0xC0: base = '`'; break;
            case 0xDB: base = '['; break;
            case 0xDC: base = '\\'; break;
            case 0xDD: base = ']'; break;
            case 0xDE: base = '\''; break;
            default: break;
            }
            if (base) {
                keys[out] = base;
                shifts[out++] = shift;
            }
        }
    }
    return out;
}

const int kRowIds[] = {
    HUNMIN_CFG_OPT_HANGUL_LAYOUT, HUNMIN_CFG_OPT_LATIN_LAYOUT,
    HUNMIN_CFG_OPT_COMMIT_UNIT, HUNMIN_CFG_OPT_AUTOSWITCH,
    HUNMIN_CFG_OPT_LANGUAGE_KEYS, HUNMIN_CFG_OPT_HANJA_KEY,
    HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, HUNMIN_CFG_OPT_CANDIDATE_MAX,
    HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT, HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI,
    HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0, HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID,
    HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS, HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS,
    HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD,
    HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED, HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET,
    HUNMIN_CFG_OPT_RESET_ALL,
};
const int kRowCount = (int)(sizeof kRowIds / sizeof kRowIds[0]);

struct RowValue {
    int id;
    int64_t iv;
    std::string sv;
};

bool fill_snapshot(hunmin_ctx *ctx, const HunminTsfConfig *cfg, const char *resolved_h,
                   const char *resolved_l, int autoswitch_data_status,
                   int candidate_data_status, hunmin_cfg_snapshot *snap) {
    static const char *h_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
    static const char *l_ids[HUNMIN_CONFIG_MAX_LAYOUTS];
    int hn = 0, ln = 0;
    if (ctx) {
        const int n = hunmin_ctx_layout_count(ctx);
        for (int i = 0; i < n; ++i) {
            const char *id = hunmin_ctx_layout_id(ctx, i);
            const char *mode = hunmin_ctx_layout_mode(ctx, i);
            if (!id || !mode) continue;
            if (strcmp(mode, "hangul") == 0 && hn < HUNMIN_CONFIG_MAX_LAYOUTS)
                h_ids[hn++] = id;
            else if (strcmp(mode, "latin") == 0 && ln < HUNMIN_CONFIG_MAX_LAYOUTS)
                l_ids[ln++] = id;
        }
    }
    memset(snap, 0, sizeof *snap);
    snap->hangul_layouts = h_ids;
    snap->hangul_layout_count = hn;
    snap->latin_layouts = l_ids;
    snap->latin_layout_count = ln;
    snap->resolved_hangul = resolved_h;
    snap->resolved_latin = resolved_l;
    snap->layout_data_missing = (hn == 0 || ln == 0) ? 1 : 0;
    snap->autoswitch_data_status = autoswitch_data_status;
    snap->candidate_data_status = candidate_data_status;
    snap->candidate_surface_present = 1;
    snap->selection_key_surface = 1;
    snap->commit_syllable = strcmp(cfg->commitUnit, "syllable") == 0 ? 1 : 0;
    snap->voice_capability = 0;
#ifdef HUNMIN_SUGGESTION_RECORD
    snap->record_build = 1;
#else
    snap->record_build = 0;
#endif
    snap->keypad_feature_present = 0;
    snap->live_host_state_known = 1;
    snap->env_record_override = cfg->envRecordOverride;
    snap->env_autoswitch = (cfg->envOverrideMask & (1u << HUNMIN_CFG_OPT_AUTOSWITCH))
                               ? cfg->autoswitch : -1;
    snap->env_hangul_layout = (cfg->envOverrideMask & (1u << HUNMIN_CFG_OPT_HANGUL_LAYOUT))
                                  ? resolved_h : nullptr;
    snap->env_latin_layout = (cfg->envOverrideMask & (1u << HUNMIN_CFG_OPT_LATIN_LAYOUT))
                                 ? resolved_l : nullptr;
    snap->env_override_mask = cfg->envOverrideMask;
    /* #498/#308 selection-key conflict owner answer (Hanja/language binding). */
    static int hk[16], hs[16], lk[16], ls[16];
    const int nhk = v1_to_canonical(cfg->hanjaKey, hk, hs, 16);
    const int nlk = v1_to_canonical(cfg->toggleKeys, lk, ls, 16);
    int host_idx = -1;
    if (nhk > 0 &&
        hunmin_config_selection_keys_conflict(cfg->candidateSelectKeys, hk, hs, nhk,
                                              &host_idx) >= 0) {
        snap->selection_key_conflict = 1;
        snap->selection_conflict_owner = "hanja_key";
    } else if (nlk > 0 &&
               hunmin_config_selection_keys_conflict(cfg->candidateSelectKeys, lk, ls, nlk,
                                                     &host_idx) >= 0) {
        snap->selection_key_conflict = 1;
        snap->selection_conflict_owner = "language_keys";
    }
    return true;
}

const char *resolve_layout_id(hunmin_ctx *ctx, const char *stored, bool hangul) {
    const char *def = hangul ? "sin3-p2" : "us-qwerty";
    const char *first = nullptr;
    if (ctx) {
        const int n = hunmin_ctx_layout_count(ctx);
        for (int i = 0; i < n; ++i) {
            const char *id = hunmin_ctx_layout_id(ctx, i);
            const char *mode = hunmin_ctx_layout_mode(ctx, i);
            if (!id || !mode) continue;
            const char *want = hangul ? "hangul" : "latin";
            if (strcmp(mode, want) != 0) continue;
            if (!first) first = id;
            if (stored && strcmp(stored, id) == 0) return id;
            if (strcmp(def, id) == 0) first = def;
        }
    }
    if (first) return first;
    return stored && *stored ? stored : def;
}

bool generation_complete(HKEY child, const std::string &eff, const std::string &reason) {
    (void)eff; (void)reason;
    for (int i = 0; i < kRowCount; ++i) {
        const hunmin_cfg_option *o = hunmin_config_by_index(kRowIds[i]);
        if (!o) return false;
        char name[128], buf[HUNMIN_CONFIG_STR_CAP], rbuf[64];
        DWORD v = 0;
        snprintf(name, sizeof name, "Effective.%s", o->id);
        if (!ReadString(child, name, buf, sizeof buf)) return false;
        snprintf(name, sizeof name, "Status.%s", o->id);
        if (!ReadDword(child, name, &v)) return false;
        snprintf(name, sizeof name, "Reason.%s", o->id);
        if (!ReadString(child, name, rbuf, sizeof rbuf)) return false;
        snprintf(name, sizeof name, "Source.%s", o->id);
        if (!ReadDword(child, name, &v)) return false;
    }
    return true;
}

int parse_effective_int(const hunmin_cfg_option *o, const char *s) {
    if (!o || !s) return 0;
    if (o->type == HUNMIN_CFG_TYPE_INT || o->type == HUNMIN_CFG_TYPE_BOOL)
        return atoi(s);
    return 0;
}

} // namespace

extern "C" int hunmin_tsf_hoststate_row_ids(const char **out, int cap) {
    int n = 0;
    for (int i = 0; i < kRowCount && n < cap; ++i) {
        const hunmin_cfg_option *o = hunmin_config_by_index(kRowIds[i]);
        if (o) out[n++] = o->id;
    }
    return n;
}

extern "C" int hunmin_tsf_selection_key_conflict(const HunminTsfConfig *cfg,
                                                 const char *select_keys,
                                                 const char **owner_out) {
    if (owner_out) *owner_out = "";
    if (!cfg || !select_keys) return -1;
    int hk[16], hs[16], lk[16], ls[16];
    const int nhk = v1_to_canonical(cfg->hanjaKey, hk, hs, 16);
    const int nlk = v1_to_canonical(cfg->toggleKeys, lk, ls, 16);
    int idx = -1;
    int rank = hunmin_config_selection_keys_conflict(select_keys, hk, hs, nhk, &idx);
    if (rank >= 0) {
        if (owner_out) *owner_out = "hanja_key";
        return rank;
    }
    rank = hunmin_config_selection_keys_conflict(select_keys, lk, ls, nlk, &idx);
    if (rank >= 0 && owner_out) *owner_out = "language_keys";
    return rank;
}

extern "C" void hunmin_tsf_hoststate_publish(HKEY root, hunmin_ctx *ctx,
                                             const HunminTsfConfig *cfg, int delivery_mode,
                                             int autoswitch_data_status,
                                             int candidate_data_status) {
    if (!root || !cfg) return;
    char path[256];
    snprintf(path, sizeof path, "%s\\%lu", kHostStateRoot,
             (unsigned long)GetCurrentProcessId());
    HKEY key = nullptr;
    if (RegCreateKeyExA(root, path, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
        return;
    /* Mark this generation incomplete until every value is written. */
    bool ok = WriteQword(key, "PublishedAtUnixMs", 0);

    const char *resolved_h = resolve_layout_id(ctx, cfg->hangulLayout, true);
    const char *resolved_l = resolve_layout_id(ctx, cfg->latinLayout, false);
    hunmin_cfg_snapshot snap = {};
    fill_snapshot(ctx, cfg, resolved_h, resolved_l, autoswitch_data_status,
                  candidate_data_status, &snap);

    const int shown = cfg->candidateShownMax;
    const int listMax = hunmin_config_candidate_list_max_effective(
        cfg->candidateListMax > 0, cfg->candidateListMax, shown);
    std::vector<RowValue> rows = {
        {HUNMIN_CFG_OPT_HANGUL_LAYOUT, 0, resolved_h},
        {HUNMIN_CFG_OPT_LATIN_LAYOUT, 0, resolved_l},
        {HUNMIN_CFG_OPT_COMMIT_UNIT, 0, cfg->commitUnit},
        {HUNMIN_CFG_OPT_AUTOSWITCH, cfg->autoswitch, ""},
        {HUNMIN_CFG_OPT_LANGUAGE_KEYS, 0, cfg->toggleKeys},
        {HUNMIN_CFG_OPT_HANJA_KEY, 0, cfg->hanjaKey},
        {HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, shown, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_MAX, listMax, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT, cfg->candidateShowExact, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI, cfg->candidateMinMarginMilli, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0, cfg->candidateGuardDist0, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID, cfg->candidateGuardSuppressValid, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_EDIT_RADIUS, cfg->candidateEditRadius, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_SELECT_KEYS, 0, cfg->candidateSelectKeys},
        {HUNMIN_CFG_OPT_SPECIAL_AUTOSWITCH_MOD, 0,
         SpecialModName(cfg->specialMods, HUNMIN_SPECIAL_AUTOSWITCH)},
        {HUNMIN_CFG_OPT_SPECIAL_VOICE_MOD, 0,
         SpecialModName(cfg->specialMods, HUNMIN_SPECIAL_VOICE)},
        {HUNMIN_CFG_OPT_SUGGESTION_RECORD_ENABLED, cfg->suggestionRecord, ""},
        {HUNMIN_CFG_OPT_SUGGESTION_RECORD_RESET, 0, ""},
        {HUNMIN_CFG_OPT_RESET_ALL, 0, ""},
    };

    for (const RowValue &rv : rows) {
        const hunmin_cfg_option *o = hunmin_config_by_index(rv.id);
        if (!o) continue;
        hunmin_cfg_result r;
        (void)hunmin_config_evaluate(rv.id, &snap, rv.iv, rv.sv.c_str(), &r);
        char name[128];
        char eff[HUNMIN_CONFIG_STR_CAP];
        if (o->type == HUNMIN_CFG_TYPE_INT || o->type == HUNMIN_CFG_TYPE_BOOL)
            snprintf(eff, sizeof eff, "%lld", (long long)r.effective_int);
        else
            snprintf(eff, sizeof eff, "%s", r.effective_str);
        const char *reason = hunmin_config_reason_code(r.reason);
        const bool resolved_default =
            (rv.id == HUNMIN_CFG_OPT_HANGUL_LAYOUT && strcmp(cfg->hangulLayout, resolved_h) != 0) ||
            (rv.id == HUNMIN_CFG_OPT_LATIN_LAYOUT && strcmp(cfg->latinLayout, resolved_l) != 0);
        if (resolved_default) reason = "resolved-default";
        snprintf(name, sizeof name, "Effective.%s", o->id);
        ok = WriteString(key, name, eff) && ok;
        snprintf(name, sizeof name, "Status.%s", o->id);
        ok = WriteDword(key, name, (DWORD)r.status) && ok;
        snprintf(name, sizeof name, "Reason.%s", o->id);
        ok = WriteString(key, name, reason) && ok;
        int source = resolved_default ? HUNMIN_TSF_SOURCE_DEFAULT : HUNMIN_TSF_SOURCE_REGISTRY;
        if (rv.id < 32 && (cfg->envOverrideMask & (1u << rv.id)))
            source = HUNMIN_TSF_SOURCE_ENV;
        if (r.reason == HUNMIN_CFG_REASON_BUILD_ABSENT)
            source = HUNMIN_TSF_SOURCE_BUILD_ABSENT;
        else if (r.reason == HUNMIN_CFG_REASON_HOST_UNSUPPORTED)
            source = HUNMIN_TSF_SOURCE_HOST_CAPABILITY;
        else if (rv.id == HUNMIN_CFG_OPT_CANDIDATE_MAX && cfg->candidateListMax <= 0)
            source = HUNMIN_TSF_SOURCE_DEFAULT;
        snprintf(name, sizeof name, "Source.%s", o->id);
        ok = WriteDword(key, name, (DWORD)source) && ok;
    }

    ok = WriteDword(key, "SchemaVersion", HUNMIN_TSF_HOSTSTATE_SCHEMA_VERSION) && ok;
    ok = WriteQword(key, "ProcessStartTime",
                    (unsigned long long)CurrentProcessStartUnixMs()) && ok;
    ok = WriteDword(key, "ConfigRevision", cfg->configRevision) && ok;
    ok = WriteDword(key, "DeliveryMode", (DWORD)delivery_mode) && ok;
    if (ok)
        ok = WriteQword(key, "PublishedAtUnixMs", (unsigned long long)NowUnixMs());
    if (!ok) {
        /* Leave the generation incomplete/stale; the previous published marker
         * is not allowed to make a partial write look current. */
        DWORD zero = 0;
        WriteQword(key, "PublishedAtUnixMs", 0);
        (void)zero;
    }
    RegCloseKey(key);
}

extern "C" void hunmin_tsf_hoststate_clear(HKEY root) {
    if (!root) return;
    char path[256];
    snprintf(path, sizeof path, "%s\\%lu", kHostStateRoot,
             (unsigned long)GetCurrentProcessId());
    RegDeleteTreeA(root, path);
}

int hunmin_tsf_hoststate_read_row(HKEY root, const char *option_id, unsigned stored_revision,
                                  char *out_effective, size_t effective_cap,
                                  int *out_status, char *out_reason, size_t reason_cap,
                                  int *out_source, unsigned *out_revision) {
    if (out_effective && effective_cap) out_effective[0] = '\0';
    if (out_reason && reason_cap) out_reason[0] = '\0';
    if (out_status) *out_status = 0;
    if (out_source) *out_source = 0;
    if (out_revision) *out_revision = 0;
    if (!root || !option_id) return HUNMIN_TSF_HOSTSTATE_ABSENT;
    const hunmin_cfg_option *req_opt = hunmin_config_find(option_id);
    if (!req_opt) return HUNMIN_TSF_HOSTSTATE_ABSENT;
    HKEY baseKey = nullptr;
    if (RegOpenKeyExA(root, kHostStateRoot, 0, KEY_READ, &baseKey) != ERROR_SUCCESS)
        return HUNMIN_TSF_HOSTSTATE_ABSENT;

    bool anySubkey = false, anyStale = false, anyLive = false, disagree = false, haveFirst = false;
    std::string firstEff, firstReason;
    int firstStatus = 0, firstSource = 0;
    unsigned firstRev = 0;
    for (DWORD idx = 0;; ++idx) {
        char subName[64];
        DWORD subLen = sizeof subName;
        LONG e = RegEnumKeyExA(baseKey, idx, subName, &subLen, nullptr, nullptr, nullptr, nullptr);
        if (e == ERROR_NO_MORE_ITEMS) break;
        if (e != ERROR_SUCCESS) break;
        anySubkey = true;
        unsigned long pid = 0;
        if (sscanf(subName, "%lu", &pid) != 1 || pid == 0) continue;
        HKEY child = nullptr;
        if (RegOpenKeyExA(baseKey, subName, 0, KEY_READ, &child) != ERROR_SUCCESS)
            continue;

        struct Gen {
            bool ok = false;
            DWORD schema = 0, revv = 0, mode = 0, stat = 0, src = 0;
            unsigned long long start = 0, pub = 0;
            char eff[HUNMIN_CONFIG_STR_CAP] = "", reason[64] = "";
        };
        auto readGen = [&]() -> Gen {
            Gen g;
            if (!ReadDword(child, "SchemaVersion", &g.schema) ||
                g.schema != HUNMIN_TSF_HOSTSTATE_SCHEMA_VERSION)
                return g;
            if (!ReadQword(child, "ProcessStartTime", &g.start) ||
                !ReadQword(child, "PublishedAtUnixMs", &g.pub) || g.pub == 0)
                return g;
            if (!ReadDword(child, "ConfigRevision", &g.revv) ||
                !ReadDword(child, "DeliveryMode", &g.mode))
                return g;
            if (!generation_complete(child, g.eff, g.reason)) return g;
            char ename[128], rname[128], sname[128], srcname[128];
            snprintf(ename, sizeof ename, "Effective.%s", option_id);
            snprintf(sname, sizeof sname, "Status.%s", option_id);
            snprintf(rname, sizeof rname, "Reason.%s", option_id);
            snprintf(srcname, sizeof srcname, "Source.%s", option_id);
            if (!ReadString(child, ename, g.eff, sizeof g.eff) ||
                !ReadDword(child, sname, &g.stat) ||
                !ReadString(child, rname, g.reason, sizeof g.reason) ||
                !ReadDword(child, srcname, &g.src))
                return g;
            g.ok = true;
            return g;
        };
        Gen g = readGen();
        if (!g.ok) g = readGen(); /* partial read retried once */
        if (!g.ok) {
            anyStale = true;
            RegCloseKey(child);
            continue;
        }
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
        bool live = false;
        if (proc) {
            const long long actual = ProcessStartUnixMs(proc);
            live = actual > 0 && llabs(actual - (long long)g.start) <= 2000;
            CloseHandle(proc);
        }
        if (!live) {
            anyStale = true;
            RegCloseKey(child);
            continue;
        }
        anyLive = true;
        if (!haveFirst) {
            haveFirst = true;
            firstEff = g.eff;
            firstReason = g.reason;
            firstStatus = (int)g.stat;
            firstSource = (int)g.src;
            firstRev = (unsigned)g.revv;
        } else if (firstEff != g.eff || firstStatus != (int)g.stat ||
                   firstReason != g.reason || firstSource != (int)g.src ||
                   firstRev != (unsigned)g.revv) {
            disagree = true;
        }
        RegCloseKey(child);
    }
    RegCloseKey(baseKey);

    if (!anyLive) {
        if (!anySubkey) return HUNMIN_TSF_HOSTSTATE_ABSENT;
        if (anyStale) return HUNMIN_TSF_HOSTSTATE_STALE;
        return HUNMIN_TSF_HOSTSTATE_ABSENT;
    }
    if (disagree) return HUNMIN_TSF_HOSTSTATE_DISAGREEMENT;
    if (out_effective && effective_cap) snprintf(out_effective, effective_cap, "%s", firstEff.c_str());
    if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "%s", firstReason.c_str());
    if (out_status) *out_status = firstStatus;
    if (out_source) *out_source = firstSource;
    if (out_revision) *out_revision = firstRev;
    if (stored_revision > firstRev) return HUNMIN_TSF_HOSTSTATE_PENDING;
    return HUNMIN_TSF_HOSTSTATE_LIVE;
}

int hunmin_tsf_hoststate_any_live(HKEY root) {
    char eff[HUNMIN_CONFIG_STR_CAP], reason[64];
    int status = 0, source = 0;
    unsigned rev = 0;
    const int st = hunmin_tsf_hoststate_read_row(
        root, "autoswitch", 0, eff, sizeof eff, &status, reason, sizeof reason,
        &source, &rev);
    return st == HUNMIN_TSF_HOSTSTATE_LIVE || st == HUNMIN_TSF_HOSTSTATE_PENDING ? 1 : 0;
}

extern "C" void hunmin_tsf_settings_row_state(HKEY root, hunmin_ctx *ctx,
                                              const HunminTsfConfig *cfg, int option_id,
                                              int desired_int, const char *desired_str,
                                              HunminTsfRowState *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    const hunmin_cfg_option *opt = hunmin_config_by_index(option_id);
    if (!opt) {
        out->status = HUNMIN_CFG_STATUS_INVALID;
        out->reason = HUNMIN_CFG_REASON_DOMAIN_INVALID;
        return;
    }
    if (desired_str == nullptr) desired_str = "";
    char eff[HUNMIN_CONFIG_STR_CAP] = "", reason[64] = "";
    int status = 0, source = 0;
    unsigned rev = 0;
    int freshness = hunmin_tsf_hoststate_read_row(
        root, opt->id, cfg ? cfg->configRevision : 0, eff, sizeof eff, &status,
        reason, sizeof reason, &source, &rev);
    if (freshness == HUNMIN_TSF_HOSTSTATE_LIVE || freshness == HUNMIN_TSF_HOSTSTATE_PENDING) {
        out->freshness = freshness;
        out->status = status;
        out->source = source;
        out->revision = rev;
        snprintf(out->effective, sizeof out->effective, "%s", eff);
        snprintf(out->reason_code, sizeof out->reason_code, "%s", reason);
        out->effective_int = parse_effective_int(opt, eff);
        out->store_writable = 0;
        return;
    }
    /* No live/pending host: shared evaluator with live-host enforcement. */
    const char *resolved_h = resolve_layout_id(ctx, cfg ? cfg->hangulLayout : "sin3-p2", true);
    const char *resolved_l = resolve_layout_id(ctx, cfg ? cfg->latinLayout : "us-qwerty", false);
    const int asStatus = ctx ? hunmin_ctx_autoswitch_data_status(ctx)
                             : HUNMIN_AUTOSWITCH_DATA_ERROR;
    const int candStatus = ctx ? hunmin_ctx_candidate_data_status(ctx, "physical", resolved_h)
                               : HUNMIN_CANDIDATE_DATA_ERROR;
    hunmin_cfg_snapshot snap = {};
    if (cfg)
        fill_snapshot(ctx, cfg, resolved_h, resolved_l, asStatus, candStatus, &snap);
    snap.enforce_live_host = 1;
    if (freshness == HUNMIN_TSF_HOSTSTATE_DISAGREEMENT) {
        snap.host_state_disagreement = 1;
    } else if (freshness == HUNMIN_TSF_HOSTSTATE_STALE) {
        snap.host_state_stale = 1;
    } else {
        snap.live_host_state_known = 0;
    }
    hunmin_cfg_result r;
    const bool layout_row = option_id == HUNMIN_CFG_OPT_HANGUL_LAYOUT ||
                            option_id == HUNMIN_CFG_OPT_LATIN_LAYOUT;
    if (layout_row) {
        const char *resolved = option_id == HUNMIN_CFG_OPT_HANGUL_LAYOUT ? resolved_h : resolved_l;
        const bool stale = desired_str && *desired_str && strcmp(desired_str, resolved) != 0;
        (void)hunmin_config_evaluate(option_id, &snap, desired_int, resolved, &r);
        if (stale && r.status == HUNMIN_CFG_STATUS_OK) {
            snprintf(out->reason_code, sizeof out->reason_code, "resolved-default");
            out->status = (int)r.status;
            out->effective_int = (int)r.effective_int;
            snprintf(out->effective, sizeof out->effective, "%s", r.effective_str);
            out->source = HUNMIN_TSF_SOURCE_DEFAULT;
            out->store_writable = 1;
            out->freshness = freshness;
            return;
        }
    } else {
        (void)hunmin_config_evaluate(option_id, &snap, desired_int, desired_str, &r);
    }
    out->freshness = freshness;
    out->status = (int)r.status;
    out->reason = (int)r.reason;
    out->store_writable = r.store_writable;
    out->effective_int = (int)r.effective_int;
    snprintf(out->effective, sizeof out->effective, "%s", r.effective_str);
    snprintf(out->reason_code, sizeof out->reason_code, "%s",
             hunmin_config_reason_code(r.reason));
    snprintf(out->detail, sizeof out->detail, "%s", r.detail);
    if (r.status == HUNMIN_CFG_STATUS_UNAVAILABLE && r.reason == HUNMIN_CFG_REASON_BUILD_ABSENT)
        out->source = HUNMIN_TSF_SOURCE_BUILD_ABSENT;
    else if (r.status == HUNMIN_CFG_STATUS_UNAVAILABLE &&
             r.reason == HUNMIN_CFG_REASON_HOST_UNSUPPORTED)
        out->source = HUNMIN_TSF_SOURCE_HOST_CAPABILITY;
    else if (cfg && option_id < 32 && (cfg->envOverrideMask & (1u << option_id)))
        out->source = HUNMIN_TSF_SOURCE_ENV;
    else
        out->source = HUNMIN_TSF_SOURCE_REGISTRY;
}
