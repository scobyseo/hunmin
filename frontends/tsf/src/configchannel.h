/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * configchannel.h - the TSF registry state channel (issue #498/FE26,
 * docs/DESIGN-FRONTEND-CONFIG.md §6.1). Issue #71 is kept: the WinUI settings
 * exe never links the engine; the TIP publishes read-back/effective/dependency
 * state under HKCU\Software\Hunmin\TSF\HostState\<pid>.
 */
#ifndef HUNMIN_TSF_CONFIGCHANNEL_H_
#define HUNMIN_TSF_CONFIGCHANNEL_H_

#include <windows.h>

#include "hunmin.h"
#include "config.h"
#include "../../common/config/hunmin_config.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    HUNMIN_TSF_HOSTSTATE_LIVE = 0,
    HUNMIN_TSF_HOSTSTATE_ABSENT = 1,
    HUNMIN_TSF_HOSTSTATE_STALE = 2,
    HUNMIN_TSF_HOSTSTATE_PENDING = 3,
    HUNMIN_TSF_HOSTSTATE_DISAGREEMENT = 4,
};

/* Source values published in HostState Source.<id>. */
enum {
    HUNMIN_TSF_SOURCE_REGISTRY = 0,
    HUNMIN_TSF_SOURCE_ENV = 1,
    HUNMIN_TSF_SOURCE_DEFAULT = 2,
    HUNMIN_TSF_SOURCE_BUILD_ABSENT = 3,
    HUNMIN_TSF_SOURCE_HOST_CAPABILITY = 4,
};

/* Publish the live TIP generation. Layout Effective values are the resolved
 * layout ids (not raw stale stored ids). PublishedAtUnixMs/ConfigRevision are
 * written last; a partial failure leaves PublishedAt 0 (readers treat it as
 * stale rather than current). */
void hunmin_tsf_hoststate_publish(HKEY root, hunmin_ctx *ctx, const HunminTsfConfig *cfg,
                                  int delivery_mode, int autoswitch_data_status,
                                  int candidate_data_status);
/* Remove this process's HostState subkey (Deactivate/teardown). */
void hunmin_tsf_hoststate_clear(HKEY root);

/* Read one canonical row's published state across all live publishers.
 * `stored_revision` > a live publisher's ConfigRevision yields PENDING while
 * still returning that effective value. Returns one of the HUNMIN_TSF_HOSTSTATE_*
 * codes. `out_effective`/`out_reason` are NUL-terminated. */
int hunmin_tsf_hoststate_read_row(HKEY root, const char *option_id, unsigned stored_revision,
                                  char *out_effective, size_t effective_cap,
                                  int *out_status, char *out_reason, size_t reason_cap,
                                  int *out_source, unsigned *out_revision);

/* 1 when at least one live, complete publisher exists. */
int hunmin_tsf_hoststate_any_live(HKEY root);

/* One rendered row state for settings surfaces (interim dialog and tests):
 * HostState per-row effective/status/reason/source when a live/pending host
 * exists, otherwise the shared evaluator with live-host enforcement
 * (dependency-gated rows become UNKNOWN_HOST; static format rows still
 * evaluate). `freshness` is one of HUNMIN_TSF_HOSTSTATE_*. */
typedef struct HunminTsfRowState {
    int status;          /* hunmin_cfg_status */
    int reason;          /* hunmin_cfg_reason */
    int source;          /* HUNMIN_TSF_SOURCE_* */
    int freshness;       /* HUNMIN_TSF_HOSTSTATE_* */
    int store_writable;
    int effective_int;
    char effective[HUNMIN_CONFIG_STR_CAP];
    char reason_code[64];
    char detail[64];
    unsigned revision;
} HunminTsfRowState;

void hunmin_tsf_settings_row_state(HKEY root, hunmin_ctx *ctx, const HunminTsfConfig *cfg,
                                   int option_id, int desired_int, const char *desired_str,
                                   HunminTsfRowState *out);
/* Shared 32-bit env-conflict owner answer for a candidate selection-key list
 * against the configured Hanja/language bindings. Returns the conflicting rank
 * or -1; `owner_out` receives "hanja_key"/"language_keys" or "". */
int hunmin_tsf_selection_key_conflict(const HunminTsfConfig *cfg, const char *select_keys,
                                      const char **owner_out);

/* All canonical row ids published in HostState (for tests/readers). */
int hunmin_tsf_hoststate_row_ids(const char **out, int cap);

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_TSF_CONFIGCHANNEL_H_ */
