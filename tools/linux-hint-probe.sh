#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-2.1-or-later
# Live GTK -> IBus -> hunmin content-type probe (issue #343).
#
# Usage: tools/linux-hint-probe.sh <build-dir> [source-dir]
#
# Environment-bound: needs dbus-run-session, a GTK3 runtime with the IBus
# immodule, a display (or xvfb-run), and a built hunmin-ibus. It starts a
# PRIVATE D-Bus session, so it cannot disturb the desktop's input method.
# Exit 77 means the host cannot run the probe; exit 1 means it ran and the
# engine did not see GTK's PASSWORD purpose.
set -euo pipefail

build=${1:-build}
root=${2:-$(cd "$(dirname "$0")/.." && pwd)}
build=$(cd "$build" && pwd)

if ! command -v dbus-run-session >/dev/null; then
    echo "linux-hint-probe: dbus-run-session is absent" >&2
    exit 77
fi
if [[ -z ${DISPLAY:-} ]] && command -v xvfb-run >/dev/null; then
    exec xvfb-run -a "$0" "$@"
fi
if [[ -z ${DISPLAY:-} ]]; then
    echo "linux-hint-probe: no DISPLAY and xvfb-run is absent" >&2
    exit 77
fi

engine=$build/frontends/ibus/hunmin-ibus
component=$build/frontends/ibus/hunmin.xml
if [[ ! -x $engine || ! -f $component ]]; then
    echo "linux-hint-probe: build the IBus frontend first: $engine" >&2
    exit 77
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed -e "s|/usr/local/bin/hunmin-ibus|$engine|" \
    -e 's|<setup>.*</setup>||' \
    "$component" > "$work/hunmin.xml"

export HUNMIN_DATA_PATH=${HUNMIN_DATA_PATH:-$root/libhunmin/data}
export HUNMIN_IBUS_HINT_PROBE=1
export GDK_BACKEND=x11
export GTK_IM_MODULE=ibus
export IBUS_COMPONENT_PATH=$work

dbus-run-session -- bash -c '
set -euo pipefail
probe_script=$1
work=$2
ibus-daemon -s -x -t none -v > "$work/ibus.log" 2>&1 &
daemon=$!
sleep 2
ibus engine hunmin >/dev/null 2>&1 || true
python3 "$probe_script" > "$work/probe.log" 2>&1
sleep 1
kill "$daemon" 2>/dev/null || true
wait "$daemon" 2>/dev/null || true
echo "--- GTK client ---"
grep -E "^(IMCTX|MODULE):" "$work/probe.log" || true
echo "--- engine-side signal ---"
grep "hunmin: content-type" "$work/ibus.log" || true
grep -q "hunmin: content-type purpose=8 hints=0 -> hint=1" "$work/ibus.log"
' hunmin-hint-probe "$root/tools/linux-hint-probe.py" "$work"
