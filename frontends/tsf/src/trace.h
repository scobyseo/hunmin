/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace.h - the TIP's adapter shim for the personal key log (docs/trace-spec.md,
 * issue #374).
 *
 * The LOG is not written here any more. frontends/common/trace/trace_session.c
 * owns the state machine, the meta line, `judged`/`mode`/`t` and the release
 * rule; frontends/common/trace/trace_dialect.c owns the bytes. This file is the
 * TSF-specific half and nothing else: it names the platform, asks the TIP's own
 * data resolution for `meta.data`, hands the session the layout the engine
 * resolved, and the judgement the engine acted on. The session clock is the
 * shared `frontends/common/session` clock.
 *
 * Its own TU (`trace.cpp`) rather than a block inside keydispatch.cpp, for one
 * measured reason: a TIP only compiles the sink under -DHUNMIN_TRACE, and no CI
 * job built that shape on Windows, so nothing compiled it at all. A one-TU
 * target (`tsf-trace-writer`, frontends/tsf/test/) now compiles and asserts it
 * in every TSF configure.
 *
 * Compiled only when HUNMIN_TRACE is on (frontends/tsf/CMakeLists.txt), so a
 * shipped TIP carries no sink, no fopen and no getenv on the key path.
 */
#ifndef HUNMIN_TSF_TRACE_H_
#define HUNMIN_TSF_TRACE_H_

#include "hunmin.h"

/* `meta.layout`: the layout id the engine actually resolved for the hangul
 * slot (the settings dialog's Apply re-resolves it on a live service). Called
 * before the first event - the sink opens on the first one - so the meta line
 * never has to guess. Empty means "not resolved", which the dialect allows. */
void hunmin_tsf_trace_set_layout(const char *id);

/* The latin slot's id (issue #374, maintainer 2026-12-05): `mode` says which
 * slot produced each key, so a capture that switched languages needs both. */
void hunmin_tsf_trace_set_latin_layout(const char *id);

/* One key, one line: clear the previous key's commit/preedit/judgement first.
 * Called at the top of each key handler that can trace. */
void hunmin_tsf_trace_reset(void);

/* The judgement the engine acted on for the key being traced, where the adapter
 * TAKES it (ApplyJudgement). -1 (or not calling it) omits the field. */
void hunmin_tsf_trace_judged(int language);

/* The layer's language AFTER the key, HUNMIN_LANGUAGE_* (-1 omits the field). */
void hunmin_tsf_trace_mode(int language);

/* One event line. `consumed` is the engine's verdict for this key. A key
 * RELEASE is not an event (the dialect's rule): the TIP's key path calls this
 * from its press handlers only, and OnKeyUp has no call site. */
void hunmin_tsf_trace_event(const hunmin_key_event *ev, const char *commit, const char *preedit, int consumed);

/* One English-passthrough line (issue #412, maintainer ruling 2026-12-19):
 * `consumed` = false, `preedit` = "", `mode` = "latin", `commit` = the
 * character the TIP handed to the host (shifted or unshifted US-QWERTY of
 * `ev->base`; empty for non-printing keys). It reports what the TIP handed
 * over, not what the host did with it. */
void hunmin_tsf_trace_passthrough(const hunmin_key_event *ev, const char *commit);

#endif /* HUNMIN_TSF_TRACE_H_ */
