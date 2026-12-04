/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace.h - the TIP's personal key-log sink (docs/trace-spec.md, issue #374).
 *
 * This is the TIP's half of the dialect: it decides the VALUES (platform,
 * layout, data, engine, the event's consumed flag) and hands them to the one
 * C/C++ writer, frontends/common/trace/trace_dialect.c, which decides the
 * BYTES. Keep it that way - a field rendered here, or an escape table here,
 * is the fourth copy issue #374 removed.
 *
 * Its own TU (`trace.cpp`) rather than an anonymous namespace inside
 * keydispatch.cpp, for one measured reason: a TIP only compiles the sink under
 * -DHUNMIN_TRACE, and no CI job built that shape on Windows, so nothing
 * compiled the sink at all. A one-TU target (`tsf-trace-writer`,
 * frontends/tsf/test/) now compiles and asserts it in every TSF configure.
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

/* One event line. `consumed` is the engine's verdict for this key. A key
 * RELEASE is not an event (the dialect's rule): the TIP's key path calls this
 * from its press handlers only, and OnKeyUp has no call site. */
void hunmin_tsf_trace_event(const hunmin_key_event *ev, const char *commit, const char *preedit, int consumed);

#endif /* HUNMIN_TSF_TRACE_H_ */
