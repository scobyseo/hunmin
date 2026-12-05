/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * trace_dialect.c — the personal key log's one C/C++ writer. See the header
 * for why it exists and the two decisions recorded there (field order, and an
 * explicit escaper instead of cJSON so the MSVC TIP can carry the same writer).
 */
#include "trace_dialect.h"

#include <string.h>

/* The one string renderer. Every value in both line shapes goes through this,
 * so a field cannot be added with a weaker escape than its neighbours. */
void hunmin_trace_write_string(FILE *f, const char *s) {
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; ++p) {
        switch (*p) {
        case '"': fputs("\\\"", f); break;
        case '\\': fputs("\\\\", f); break;
        case '\n': fputs("\\n", f); break;
        case '\r': fputs("\\r", f); break;
        case '\t': fputs("\\t", f); break;
        default:
            if (*p < 0x20)
                fprintf(f, "\\u%04x", *p);
            else
                fputc(*p, f);
        }
    }
    fputc('"', f);
}

/* `"name":` with a leading comma when it is not the first field. Returning
 * whether something was written keeps the caller from tracking that itself. */
static int field_string(FILE *f, int *first, const char *name, const char *value) {
    if (!value) return 0;
    if (!*first) fputc(',', f);
    *first = 0;
    fputc('"', f);
    fputs(name, f);
    fputs("\":", f);
    hunmin_trace_write_string(f, value);
    return 1;
}

void hunmin_trace_write_meta(FILE *f, const hunmin_trace_meta *m) {
    if (!m) return;
    fputs("{\"meta\":{", f);
    int first = 1;
    /* FIELD ORDER lives here, once. `engine` sits after `started` and before
     * the optional provenance, so the two fields that identify the run are
     * adjacent. */
    field_string(f, &first, "platform", m->platform);
    /* Both slots (issue #374, maintainer 2026-12-05): a capture that switched
     * languages is only replayable when the log names the layout of each, and
     * `mode` says which one produced a key. */
    field_string(f, &first, "layout", m->layout);
    field_string(f, &first, "latin_layout", m->latin_layout);
    field_string(f, &first, "data", m->data);
    field_string(f, &first, "case", m->case_label);
    field_string(f, &first, "dialect", m->dialect);
    field_string(f, &first, "started", m->started);
    field_string(f, &first, "engine", m->engine);
    field_string(f, &first, "source", m->source);
    if (m->resumed) {
        if (!first) fputc(',', f);
        fputs("\"resumed\":true", f);
    }
    fputs("}}\n", f);
}

void hunmin_trace_write_event(FILE *f, const hunmin_trace_event *e) {
    if (!e) return;
    /* `in` is always present: the shared key identity, so an analyser needs no
     * platform table (docs/trace-spec.md). */
    if (e->key)
        fprintf(f, "{\"in\":{\"base\":%u,\"shift\":%u,\"mods\":%u,\"id\":%u}",
                e->key->base, e->key->shift, e->key->mods, (unsigned)e->key->id);
    else
        fputs("{\"in\":{\"base\":0,\"shift\":0,\"mods\":0,\"id\":0}", f);

    int first = 0; /* `in` is already written: every later field needs a comma */
    field_string(f, &first, "char", e->char_text);
    fputs(",\"commit\":", f);
    hunmin_trace_write_string(f, e->commit ? e->commit : "");
    fputs(",\"preedit\":", f);
    hunmin_trace_write_string(f, e->preedit ? e->preedit : "");
    field_string(f, &first, "judged", e->judged);
    field_string(f, &first, "mode", e->mode);
    if (e->key && e->key->language_key) fputs(",\"lang\":true", f);
    if (e->t_ms >= 0) fprintf(f, ",\"t\":%lld", e->t_ms);
    if (e->has_raw) fprintf(f, ",\"raw\":%u", e->raw);
    fprintf(f, ",\"consumed\":%s}\n", e->consumed ? "true" : "false");
}

void hunmin_trace_write_flush(FILE *f, const char *text) {
    fputs("{\"flush\":", f);
    hunmin_trace_write_string(f, text ? text : "");
    fputs("}\n", f);
}
