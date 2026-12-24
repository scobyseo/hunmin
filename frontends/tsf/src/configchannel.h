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

/* Publish the live TIP generation. PublishedAtUnixMs/ConfigRevision are
 * written last; a failure leaves the previous generation (readers treat it as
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

#ifdef __cplusplus
}
#endif

#endif /* HUNMIN_TSF_CONFIGCHANNEL_H_ */
