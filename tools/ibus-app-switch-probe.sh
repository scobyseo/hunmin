#!/bin/bash
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Reproduce issue #342's app-switch sequence in a PRIVATE X session, with a
# TRACE build of the IBus engine, and leave the key log for analysis.
#
#   tools/ibus-app-switch-probe.sh [stage-dir]
#
# Nothing in the live Wayland session, the running IBus daemon or /usr is
# changed. All children (bus, Xephyr, daemon, two GTK clients) are started by
# this script and killed by PID in its EXIT trap -- never by a name match.
#
# The sequence, repeated for each cycle:
#   app A: type a Hangul word in sin3-p2, end it with a boundary
#   focus B (xdotool windowfocus)         <- the candidate app switch
#   app B: press the Hangul/English key, type the Latin word `hello`, boundary
#   focus A back
#   app A: press the Hangul/English key, then type what the person INTENDS as
#          가 (sin3-p2 `k` + `p`); what lands is the observation
#
# The personal log carries the engine PID per file, `mode` per key, the
# Han/Eng press as `lang`, `consumed`, and `judged` when the boundary acts.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
STAGE=${1:-$(mktemp -d /tmp/hunmin-appswitch.XXXXXX)}
mkdir -p "$STAGE"
say() { printf '%s\n' "$*"; }
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

TRACE="$ROOT/build-trace/frontends/ibus/hunmin-ibus"
TRACE_LIB="$ROOT/build-trace/libhunmin.so.0"
DATA=/usr/share/hunmin
[ -x "$TRACE" ] || die "no trace engine at $TRACE -- cmake -B build-trace -DHUNMIN_TRACE=ON && cmake --build build-trace --target hunmin-ibus"
[ -d "$DATA/layouts" ] || die "no layouts in $DATA"
for t in Xephyr xwininfo xdotool ibus-daemon ibus gnome-text-editor python3; do
    command -v "$t" >/dev/null 2>&1 || die "missing $t"
done

PIDS=()
cleanup() {
    for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null || true; done
    for _ in $(seq 1 20); do
        alive=0
        for p in "${PIDS[@]}"; do kill -0 "$p" 2>/dev/null && alive=1; done
        [ "$alive" -eq 0 ] && break
        sleep 0.1
    done
    for p in "${PIDS[@]}"; do kill -KILL "$p" 2>/dev/null || true; done
}
trap cleanup EXIT INT TERM

export XDG_CONFIG_HOME="$STAGE/config" XDG_DATA_HOME="$STAGE/data" XDG_CACHE_HOME="$STAGE/cache"
export XDG_STATE_HOME="$STAGE/state"
export XDG_RUNTIME_DIR="$STAGE/runtime"
mkdir -p "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$XDG_STATE_HOME" "$XDG_RUNTIME_DIR"

# Private session bus: the desktop's bus is never touched.
dbus-daemon --session --fork --print-address=1 --print-pid=1 >"$STAGE/bus" 2>/dev/null
BUS_PID=$(sed -n 2p "$STAGE/bus" | tr -d ' ')
export DBUS_SESSION_BUS_ADDRESS=$(sed -n 1p "$STAGE/bus")
PIDS+=("$BUS_PID")

disp=""
for n in 90 91 92 93; do
    [ -e "/tmp/.X$n-lock" ] || { disp=":$n"; break; }
done
[ -n "$disp" ] || die "no free nested display (90-93)"
Xephyr "$disp" -screen 1280x800x24 -ac -nolisten tcp >"$STAGE/xephyr.log" 2>&1 &
PIDS+=($!)
for _ in $(seq 1 60); do
    xwininfo -root -display "$disp" >/dev/null 2>&1 && break
    sleep 0.1
done
xwininfo -root -display "$disp" >/dev/null 2>&1 || { cat "$STAGE/xephyr.log"; die "Xephyr did not come up"; }

export DISPLAY="$disp" GDK_BACKEND=x11 GTK_IM_MODULE=ibus
unset WAYLAND_DISPLAY XDG_SESSION_TYPE XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP DESKTOP_SESSION
# run-d3.sh's combination: an in-memory config and memconf, with NO panel.
# The dconf + gtk3-panel combination on this Wayland host made
# ibus_bus_set_global_engine time out (measured 2026-11-30).
export GSETTINGS_BACKEND=memory
# The engine reads the STORE after init, so the env seam alone is overwritten
# by the schema default (OFF). Stage a schema with the default flipped: this
# changes the test session only, never /usr/share/glib-2.0/schemas.
SCHEMA_DIR="$STAGE/schemas"
mkdir -p "$SCHEMA_DIR"
cp /usr/share/glib-2.0/schemas/org.freedesktop.ibus.engine.hunmin.gschema.xml "$SCHEMA_DIR/"
sed -i 's|<default>false</default>|<default>true</default>|' \
    "$SCHEMA_DIR/org.freedesktop.ibus.engine.hunmin.gschema.xml"
glib-compile-schemas "$SCHEMA_DIR"
export GSETTINGS_SCHEMA_DIR="$SCHEMA_DIR"

# The COMPONENT XML is staged so IBus spawns OUR trace engine, with the trace
# log path and data path in its environment. This is the zero-root variant of
# tools/ibus-trace-enable.sh's wrapper, inside a private bus.
LOGDIR="$XDG_STATE_HOME/hunmin"
mkdir -p -m 0700 "$LOGDIR"

# Install the trace engine + its lib into a PRIVATE prefix and point the
# staged component at it. IBus spawns the <exec> path itself with a clean
# environment; a checkout path with a RUNPATH and no data dir leaves the
# engine declining every key (tools/ibus-trace-enable.sh's measured failure).
PREFIX="$STAGE/prefix"
mkdir -p "$PREFIX/lib" "$PREFIX/bin"
install -m 0755 "$TRACE" "$PREFIX/bin/hunmin-ibus-trace"
cp -L "$TRACE_LIB" "$PREFIX/lib/libhunmin.so.0"
cat >"$PREFIX/bin/hunmin-ibus" <<WRAP
#!/bin/sh
umask 077
: "\${HUNMIN_TRACE_OUT:=$LOGDIR/key-log-\$(date +%Y%m%d-%H%M%S)-\$$.jsonl}"
export HUNMIN_TRACE_OUT
export HUNMIN_TRACE_RAW=1
export HUNMIN_IBUS_AUTOSWITCH=1
export HUNMIN_DATA_PATH="$DATA"
export LD_LIBRARY_PATH="$PREFIX/lib:\${LD_LIBRARY_PATH:-}"
exec "$PREFIX/bin/hunmin-ibus-trace" "\$@"
WRAP
chmod 0755 "$PREFIX/bin/hunmin-ibus"
COMP="$XDG_CONFIG_HOME/ibus/component/hunmin.xml"
mkdir -p "$(dirname "$COMP")"
# Copy the PACKAGED descriptor and rewrite only <exec>. The hand-written
# minimal XML registered the engine but made SetGlobalEngine time out on this
# host (measured 2026-11-30): the descriptor carries more than the name.
sed "s|<exec>.*</exec>|<exec>$PREFIX/bin/hunmin-ibus --ibus</exec>|" \
    /usr/share/ibus/component/hunmin.xml >"$COMP"
export IBUS_COMPONENT_PATH="$XDG_CONFIG_HOME/ibus/component"
export HUNMIN_IBUS_LAYOUT=sin3-p2-basic
# The private bus has the schema default (autoswitch off), so no boundary
# judgement would ever run. Same seam tools/ibus-real-use.sh uses for the
# D1-proven ON path; no config-store decision is implied (issue #342).
export HUNMIN_IBUS_AUTOSWITCH=1

MEMCONF=$(command -v ibus-memconf 2>/dev/null || echo /usr/libexec/ibus-memconf)
ibus-daemon -x -c "$MEMCONF" -p disable >"$STAGE/ibus.log" 2>&1 &
PIDS+=($!)
for _ in $(seq 1 80); do
    ibus list-engine 2>/dev/null | grep -qi hunmin && break
    sleep 0.1
done
say "engines: $(ibus list-engine 2>&1 | tr '\n' ' ')"
ibus list-engine 2>/dev/null | grep -qi hunmin ||
    { tail -30 "$STAGE/ibus.log"; die "trace engine did not register"; }
ibus engine hunmin >"$STAGE/engine-set.log" 2>&1 ||
    { cat "$STAGE/engine-set.log"; tail -30 "$STAGE/ibus.log"; die "could not select hunmin"; }

# Two real GTK clients, each with its own entry. Window switching is real X
# focus movement, not a harness-internal reset.
# The harness has one fixed WINDOW_TITLE, so a staged copy gives each client
# a distinguishable title without editing the tree.
HARNESS_A="$ROOT/tests/e2e/gtk-harness.py"
HARNESS_B="$STAGE/gtk-harness-b.py"
sed 's/WINDOW_TITLE = "hunmin-gtk-harness"/WINDOW_TITLE = "hunmin-probe-B"/' \
    "$HARNESS_A" >"$HARNESS_B"
python3 "$HARNESS_A" >"$STAGE/app-a.log" 2>&1 &
PIDS+=($!)
python3 "$HARNESS_B" >"$STAGE/app-b.log" 2>&1 &
PIDS+=($!)
for _ in $(seq 1 80); do
    grep -q READY "$STAGE/app-a.log" && grep -q READY "$STAGE/app-b.log" && break
    sleep 0.1
done
grep -q READY "$STAGE/app-a.log" && grep -q READY "$STAGE/app-b.log" ||
    { tail -20 "$STAGE/app-a.log" "$STAGE/app-b.log"; die "harnesses not ready"; }

WIN_A=$(xdotool search --name hunmin-gtk-harness | tail -1)
WIN_B=$(xdotool search --name hunmin-probe-B | tail -1)
[ -n "$WIN_A" ] && [ -n "$WIN_B" ] || die "could not find both windows"
say "display: $disp   windows: A=$WIN_A B=$WIN_B"
say "log dir: $LOGDIR"

type_keys() { python3 "$ROOT/tests/e2e/xtest-type.py" "$disp" "$1" 40; }
wait_gap() { sleep 0.7; }

for cycle in 1 2 3; do
    say "--- cycle $cycle ---"
    xdotool windowfocus --sync "$WIN_A"; wait_gap
    # A: a Hangul word, ended by a declined space (boundary judgement possible)
    type_keys 'rk  '
    wait_gap

    xdotool windowfocus --sync "$WIN_B"; wait_gap
    # B: one language press, a Latin word, a boundary -> mode after is latin
    xdotool key --clearmodifiers Alt_R
    wait_gap
    type_keys 'hello '
    wait_gap

    xdotool windowfocus --sync "$WIN_A"; wait_gap
    # A again: press the language key, then the INTENDED 가 (`k` + `p`).
    xdotool key --clearmodifiers Alt_R
    wait_gap
    # sin3-p2-basic: 가 == k + f (tools/jamo-keytable.py, per-slot probe).
    type_keys 'kf '
    wait_gap
done

# A second, adversarial round: press the language key BETWEEN the two keys
# of 가. This is the shape the report describes (a Hangul `k` followed by a
# Latin reading of the next key) and is what a focus/boundary event could do.
say "--- adversarial: language key between the two keys of 가 ---"
xdotool windowfocus --sync "$WIN_A"; wait_gap
type_keys 'k'
xdotool key --clearmodifiers Alt_R
wait_gap
type_keys 'f '

# Let the last commit settle before the engine teardown writes its log.
sleep 1
say "=== logs written ==="
ls -l "$LOGDIR"/*.jsonl 2>/dev/null || die "no key log was written"
say "=== app A final buffer ==="
grep '^TEXT:' "$STAGE/app-a.log" | tail -3 || true
say "=== app B final buffer ==="
grep '^TEXT:' "$STAGE/app-b.log" | tail -3 || true
say "=== analyse ==="
python3 "$ROOT/tools/ibus-first-key-probe.py" --log "$LOGDIR"/key-log-*.jsonl
say "STAGE=$STAGE  (kept for inspection; nothing in the live session changed)"
