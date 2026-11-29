/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * inputscope.h - the TSF half of the shared editor-hint seam (issue #344).
 * Reads GUID_PROP_INPUTSCOPE through ITfContext::GetProperty, the same
 * pipeline displayattr.cpp already uses for GUID_PROP_ATTRIBUTE.
 */
#ifndef HUNMIN_TSF_INPUTSCOPE_H_
#define HUNMIN_TSF_INPUTSCOPE_H_

#include <inputscope.h>
#include <msctf.h>

#include "hunmin/editor_hint.h"

/* Pure mapping, exported for tier F1 so the decision table can be asserted
 * without a live TSF context. Secure scopes win over every other value a
 * field may advertise. */
hunmin_editor_hint hunmin_tsf_editor_hint_from_scopes(const InputScope *scopes, UINT count);

/* The context read: one synchronous read-only edit session, GetValue ->
 * ITfInputScope -> GetInputScopes. A host that does not advertise the
 * property answers HUNMIN_EDITOR_HINT_DEFAULT (fail open). */
hunmin_editor_hint hunmin_tsf_editor_hint_from_context(ITfContext *ctx);

#endif /* HUNMIN_TSF_INPUTSCOPE_H_ */
