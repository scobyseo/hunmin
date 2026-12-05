#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""GTK side of tools/linux-hint-probe.sh.

A real GtkEntry with InputPurpose.PASSWORD, focused the same way the D3 GTK
harness focuses its entry (there is no window manager on the test display), so
a GTK immodule that is actually selected sends set-content-type to IBus. The
engine-side half of the measurement is read from the daemon log by the shell
driver, not guessed from this process.
"""

import argparse
import os
import sys

import gi  # type: ignore[import] -- PyGObject is an optional host dependency (Linux/X11)

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, GLib, Gtk  # type: ignore[import] -- dynamic, and an optional host dependency


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=5.0)
    args = ap.parse_args()

    window = Gtk.Window(title="hunmin-hint-probe")
    entry = Gtk.Entry()
    entry.set_input_purpose(Gtk.InputPurpose.PASSWORD)
    window.add(entry)
    window.show_all()

    probe = Gtk.IMMulticontext()
    probe.focus_in()
    print("IMCTX:" + (probe.get_context_id() or "none"), flush=True)
    probe.focus_out()

    mapped = []
    with open("/proc/self/maps") as fh:
        for line in fh:
            if "im-ibus.so" in line:
                mapped.append(line.strip())
    print("MODULE:ibus=" + ("yes" if mapped else "no"), flush=True)

    def take_focus():
        gw = window.get_window()
        if gw is not None and not entry.has_focus():
            gw.focus(Gdk.CURRENT_TIME)
        return True

    GLib.timeout_add(200, take_focus)
    GLib.timeout_add(int(args.seconds * 1000), Gtk.main_quit)
    Gtk.main()
    return 0


if __name__ == "__main__":
    sys.exit(main())
