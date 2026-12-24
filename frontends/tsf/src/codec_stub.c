/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Stand-in for the engine layer writer in the standalone shared codec DLL:
 * the WinUI settings exe only validates selection-key grammar (never applies
 * to a layer), and issue #71 forbids linking the engine into the settings exe.
 */
#include "hunmin.h"

bool hunmin_buffered_preedit_set_option(hunmin_buffered_preedit *l, const char *name, int value) {
    (void)l; (void)name; (void)value;
    return false;
}
