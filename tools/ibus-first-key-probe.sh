#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Collect issue #342's host half in one place, read-only:
#
#   tools/ibus-first-key-probe.sh              # this host, whatever log dir it has
#   HUNMIN_LOG_DIR=/path/to/logs tools/ibus-first-key-probe.sh
#
# It records `use-global-engine`, the state of tools/ibus-trace-enable.sh, the
# engine's live status, and every personal log found -- then hands the logs to
# tools/ibus-first-key-probe.py. It NEVER enables the trace, restarts IBus,
# writes /usr, or touches a daemon. The maintainer runs enable/restart/reproduce
# on the Ubuntu host; this script is what to run BEFORE and AFTER that sequence.
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
LOG_DIR=${HUNMIN_LOG_DIR:-${XDG_STATE_HOME:-$HOME/.local/state}/hunmin}
say() { printf '%s\n' "$*"; }

say "=== host (this is NOT the Ubuntu 22.04 host the issue names) ==="
say "  date: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
say "  uname: $(uname -sr)"
if command -v lsb_release >/dev/null 2>&1; then
    say "  distro: $(lsb_release -ds 2>/dev/null || echo unknown)"
fi
say "  ibus: $(ibus version 2>/dev/null | head -1 || echo absent)"
if command -v gsettings >/dev/null 2>&1; then
    say "  use-global-engine: $(gsettings get org.freedesktop.ibus.general use-global-engine 2>&1)"
else
    say "  use-global-engine: NOT MEASURED (gsettings absent)"
fi

say ""
say "=== trace wrapper status ==="
sh "$ROOT/tools/ibus-trace-enable.sh" status

say ""
say "=== live engine status ==="
sh "$ROOT/tools/ibus-engine-status.sh"

say ""
say "=== personal logs ==="
if [ ! -d "$LOG_DIR" ]; then
    say "  no log directory at $LOG_DIR"
    exit 0
fi
set -- "$LOG_DIR"/key-log-*.jsonl
if [ ! -f "$1" ]; then
    say "  no key-log-*.jsonl in $LOG_DIR"
    exit 0
fi
for f in "$@"; do
    say "  $(wc -l <"$f") lines  $(basename "$f")"
done
say ""
python3 "$ROOT/tools/ibus-first-key-probe.py" "$@"
