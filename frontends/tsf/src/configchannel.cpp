/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * configchannel.cpp - TSF registry HostState publisher/reader (issue #498).
 */
#include "configchannel.h"

#include "../../common/config/hunmin_config.h"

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
    DWORD type = 0, size = (DWORD)cap;
    if (RegQueryValueExA(key, name, nullptr, &type, (BYTE *)out, &size) != ERROR_SUCCESS)
        return false;
    if (type != REG_SZ || size == 0) return false;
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

/* Parse "v1:<fn>:<mods>;..." and return the modifier spelling for fn. */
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
            unsigned v1 = 0, f = 0, m = 0;
            if (sscanf(entry, "v1:%u:%u", &f, &m) == 2 && (int)f == fn)
                return ModsName(m);
            (void)v1;
        }
        if (!end) break;
        p = end + 1;
    }
    return "";
}

struct RowValue {
    int id;
    int64_t iv;
    std::string sv;
};

} // namespace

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
    hunmin_cfg_snapshot snap = {};
    snap.hangul_layouts = h_ids;
    snap.hangul_layout_count = hn;
    snap.latin_layouts = l_ids;
    snap.latin_layout_count = ln;
    snap.resolved_hangul = cfg->hangulLayout;
    snap.resolved_latin = cfg->latinLayout;
    snap.layout_data_missing = (hn == 0 || ln == 0) ? 1 : 0;
    snap.autoswitch_data_status = autoswitch_data_status;
    snap.candidate_data_status = candidate_data_status;
    snap.candidate_surface_present = 1;
    snap.selection_key_surface = 1;
    snap.commit_syllable = strcmp(cfg->commitUnit, "syllable") == 0 ? 1 : 0;
    snap.voice_capability = 0;
#ifdef HUNMIN_SUGGESTION_RECORD
    snap.record_build = 1;
#else
    snap.record_build = 0;
#endif
    snap.keypad_feature_present = 0;
    snap.live_host_state_known = 1;
    snap.env_record_override = cfg->envRecordOverride;
    snap.env_autoswitch = (cfg->envOverrideMask & (1u << HUNMIN_CFG_OPT_AUTOSWITCH))
                              ? cfg->autoswitch : -1;
    snap.env_hangul_layout = (cfg->envOverrideMask & (1u << HUNMIN_CFG_OPT_HANGUL_LAYOUT))
                                 ? cfg->hangulLayout : nullptr;
    snap.env_latin_layout = (cfg->envOverrideMask & (1u << HUNMIN_CFG_OPT_LATIN_LAYOUT))
                                ? cfg->latinLayout : nullptr;
    snap.env_override_mask = cfg->envOverrideMask;

    const int shown = cfg->candidateShownMax;
    const int listMax = hunmin_config_candidate_list_max_effective(
        cfg->candidateListMax > 0, cfg->candidateListMax, shown);
    std::vector<RowValue> rows = {
        {HUNMIN_CFG_OPT_HANGUL_LAYOUT, 0, cfg->hangulLayout},
        {HUNMIN_CFG_OPT_LATIN_LAYOUT, 0, cfg->latinLayout},
        {HUNMIN_CFG_OPT_COMMIT_UNIT, 0, cfg->commitUnit},
        {HUNMIN_CFG_OPT_AUTOSWITCH, cfg->autoswitch, ""},
        {HUNMIN_CFG_OPT_LANGUAGE_KEYS, 0, cfg->toggleKeys},
        {HUNMIN_CFG_OPT_HANJA_KEY, 0, cfg->hanjaKey},
        {HUNMIN_CFG_OPT_CANDIDATE_SHOWN_MAX, shown, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_MAX, listMax, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_SHOW_EXACT, cfg->candidateShowExact, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_MIN_MARGIN_MILLI, cfg->candidateMinMarginMilli, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_GUARD_DIST0, cfg->candidateGuardDist0, ""},
        {HUNMIN_CFG_OPT_CANDIDATE_GUARD_SUPPRESS_VALID,
         cfg->candidateGuardSuppressValid, ""},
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
        const char *eff = (o->type == HUNMIN_CFG_TYPE_INT || o->type == HUNMIN_CFG_TYPE_BOOL)
                              ? "" : r.effective_str;
        char effNum[32] = "";
        if (o->type == HUNMIN_CFG_TYPE_INT || o->type == HUNMIN_CFG_TYPE_BOOL ||
            r.effective_str[0] == '\0') {
            snprintf(effNum, sizeof effNum, "%lld",
                     (long long)(o->type == HUNMIN_CFG_TYPE_INT ||
                                         o->type == HUNMIN_CFG_TYPE_BOOL
                                     ? r.effective_int : rv.iv));
            eff = effNum;
        }
        snprintf(name, sizeof name, "Effective.%s", o->id);
        WriteString(key, name, eff);
        snprintf(name, sizeof name, "Status.%s", o->id);
        WriteDword(key, name, (DWORD)r.status);
        snprintf(name, sizeof name, "Reason.%s", o->id);
        WriteString(key, name, hunmin_config_reason_code(r.reason));
        int source = HUNMIN_TSF_SOURCE_REGISTRY;
        if (rv.id < 32 && (cfg->envOverrideMask & (1u << rv.id)))
            source = HUNMIN_TSF_SOURCE_ENV;
        if (r.reason == HUNMIN_CFG_REASON_BUILD_ABSENT)
            source = HUNMIN_TSF_SOURCE_BUILD_ABSENT;
        else if (r.reason == HUNMIN_CFG_REASON_HOST_UNSUPPORTED)
            source = HUNMIN_TSF_SOURCE_HOST_CAPABILITY;
        else if (rv.id == HUNMIN_CFG_OPT_CANDIDATE_MAX && cfg->candidateListMax <= 0)
            source = HUNMIN_TSF_SOURCE_DEFAULT;
        snprintf(name, sizeof name, "Source.%s", o->id);
        WriteDword(key, name, (DWORD)source);
    }

    /* Publish commit markers last. */
    WriteDword(key, "SchemaVersion", HUNMIN_TSF_HOSTSTATE_SCHEMA_VERSION);
    WriteQword(key, "ProcessStartTime", (unsigned long long)CurrentProcessStartUnixMs());
    WriteDword(key, "ConfigRevision", cfg->configRevision);
    WriteDword(key, "DeliveryMode", (DWORD)delivery_mode);
    WriteQword(key, "PublishedAtUnixMs", (unsigned long long)NowUnixMs());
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
    char base[128];
    snprintf(base, sizeof base, "%s", kHostStateRoot);
    HKEY baseKey = nullptr;
    if (RegOpenKeyExA(root, base, 0, KEY_READ, &baseKey) != ERROR_SUCCESS)
        return HUNMIN_TSF_HOSTSTATE_ABSENT;

    bool anySubkey = false, anyStale = false, anyLive = false, disagree = false, haveFirst = false;
    char firstEff[HUNMIN_CONFIG_STR_CAP] = "", firstReason[64] = "";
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
        char childPath[192];
        snprintf(childPath, sizeof childPath, "%s\\%s", base, subName);
        HKEY child = nullptr;
        if (RegOpenKeyExA(baseKey, subName, 0, KEY_READ, &child) != ERROR_SUCCESS)
            continue;

        auto readOnce = [&](char *eff, size_t effCap, int *status, char *reason,
                            size_t reasonCap, int *source, unsigned *rev,
                            unsigned long long *startOut, unsigned long long *pubOut) -> bool {
            DWORD schema = 0, revv = 0, mode = 0, stat = 0, src = 0;
            unsigned long long start = 0, pub = 0;
            char effName[128], reasonName[128], statusName[128], sourceName[128];
            snprintf(effName, sizeof effName, "Effective.%s", option_id);
            snprintf(statusName, sizeof statusName, "Status.%s", option_id);
            snprintf(reasonName, sizeof reasonName, "Reason.%s", option_id);
            snprintf(sourceName, sizeof sourceName, "Source.%s", option_id);
            if (!ReadDword(child, "SchemaVersion", &schema) ||
                schema != HUNMIN_TSF_HOSTSTATE_SCHEMA_VERSION)
                return false;
            if (!ReadQword(child, "ProcessStartTime", &start) ||
                !ReadQword(child, "PublishedAtUnixMs", &pub) || pub == 0)
                return false;
            if (!ReadDword(child, "ConfigRevision", &revv) ||
                !ReadDword(child, "DeliveryMode", &mode))
                return false;
            if (!ReadString(child, effName, eff, effCap) ||
                !ReadDword(child, statusName, &stat) ||
                !ReadString(child, reasonName, reason, reasonCap) ||
                !ReadDword(child, sourceName, &src))
                return false;
            *status = (int)stat;
            *source = (int)src;
            *rev = (unsigned)revv;
            if (startOut) *startOut = start;
            if (pubOut) *pubOut = pub;
            return true;
        };

        char eff[HUNMIN_CONFIG_STR_CAP] = "", reason[64] = "";
        int status = 0, source = 0;
        unsigned rev = 0;
        unsigned long long start = 0, pub = 0;
        bool complete = readOnce(eff, sizeof eff, &status, reason, sizeof reason,
                                 &source, &rev, &start, &pub);
        if (!complete) {
            /* partial read retried once, then stale */
            complete = readOnce(eff, sizeof eff, &status, reason, sizeof reason,
                                &source, &rev, &start, &pub);
        }
        if (!complete) {
            anyStale = true;
            RegCloseKey(child);
            continue;
        }
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
        bool live = false;
        if (proc) {
            const long long actual = ProcessStartUnixMs(proc);
            live = actual > 0 && llabs(actual - (long long)start) <= 2000;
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
            snprintf(firstEff, sizeof firstEff, "%s", eff);
            snprintf(firstReason, sizeof firstReason, "%s", reason);
            firstStatus = status;
            firstSource = source;
            firstRev = rev;
        } else {
            if (strcmp(firstEff, eff) != 0 || firstStatus != status ||
                strcmp(firstReason, reason) != 0 || firstSource != source)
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
    if (out_effective && effective_cap) snprintf(out_effective, effective_cap, "%s", firstEff);
    if (out_reason && reason_cap) snprintf(out_reason, reason_cap, "%s", firstReason);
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
