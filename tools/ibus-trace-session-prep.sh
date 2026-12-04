#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Is this machine ready to record a real session's key log, and from WHICH
# engine? Read-only: it starts nothing, restarts nothing and writes nothing.
#
#   tools/ibus-trace-session-prep.sh          # state + the two commands to run
#
# WHY THIS EXISTS. Two failures cost a session each, and both are invisible from
# the outside:
#
#   1. A log is analysed days later, next to another log from another build.
#      Until issue #374 nothing in the file said which build wrote it, so this
#      script compared the installed engine's bytes with the one just built.
#      That comparison was path-dependent (the engine embeds its build
#      directory, so a rebuild in another worktree read as "an OLDER build"),
#      and `meta.engine` now answers the question from the log itself. The
#      comparison is RETIRED; what remains is whether the sink is installed at
#      all, and the build id this branch will write.
#   2. IBus spawns the engine with the DAEMON's environment. A HUNMIN_TRACE_OUT
#      left there by another session (measured: ~/hunmin-traces/fe18.jsonl)
#      diverts the log. `enable` writes a wrapper that owns the variable
#      (issue #369, commit 17f7c43), so this check reports what the daemon
#      carries rather than trusting it.
#
# Exit: 0 ready (wrapper installed, a trace build exists, data is present),
# 1 not ready (the printed commands fix it), 2 no trace build.
set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILT="$ROOT/build-trace/frontends/ibus/hunmin-ibus"
WRAPPER=/usr/bin/hunmin-ibus
INSTALLED=/usr/local/lib/hunmin/hunmin-ibus-trace
LOGDIR="${XDG_STATE_HOME:-$HOME/.local/state}/hunmin"
DATA=${HUNMIN_TRACE_DATA:-/usr/share/hunmin}

say() { printf '%s\n' "$*"; }
ok() { printf '  ok    %s\n' "$*"; }
warn() { printf '  WARN  %s\n' "$*"; }
bad() { printf '  ----  %s\n' "$*"; }

ready=0

say "=== 1. the engine this branch builds"
if [ ! -x "$BUILT" ]; then
    bad "no trace engine at $BUILT — cmake -B build-trace -DHUNMIN_TRACE=ON && cmake --build build-trace"
    exit 2
fi
if strings "$BUILT" | grep -q HUNMIN_TRACE_OUT; then
    ok "$BUILT carries the personal-key sink"
else
    bad "$BUILT has no sink — it was configured without -DHUNMIN_TRACE=ON"
    exit 2
fi
say "        sha256 $(sha256sum "$BUILT" | cut -d' ' -f1)"
BUILD_ID_HEADER="$ROOT/build-trace/generated/hunmin-build-id.h"
if [ -f "$BUILD_ID_HEADER" ]; then
    say "        meta.engine $(sed -n 's/^#define HUNMIN_BUILD_ID "\(.*\)"$/\1/p' "$BUILD_ID_HEADER")"
else
    warn "no $BUILD_ID_HEADER — rebuild so the log can name its producer"
fi

say "=== 2. what is installed"
if [ -f "$WRAPPER" ] && head -2 "$WRAPPER" | grep -q "hunmin trace wrapper"; then
    ok "$WRAPPER is the trace wrapper"
else
    warn "$WRAPPER is not the trace wrapper — logging is off until 'enable'"
fi
if [ -f "$INSTALLED" ]; then
    # The build's identity is in the log now (`meta.engine`), not in a byte
    # comparison: the engine embeds its build directory, so cmp across
    # worktrees is a false "OLDER build" (retired with issue #374).
    ok "an engine is installed at $INSTALLED — the log's meta.engine names it"
else
    warn "no installed engine at $INSTALLED"
fi

say "=== 3. what the daemon carries (IBus spawns the engine with THIS)"
pid=$(ps -eo pid=,args= | awk '$2 ~ /ibus-daemon/ {print $1; exit}')
if [ -n "${pid:-}" ]; then
    envs=$(tr '\0' '\n' <"/proc/$pid/environ" 2>/dev/null | grep -E '^HUNMIN_' || true)
    if [ -n "$envs" ]; then
        warn "ibus-daemon ($pid) carries: $(printf '%s' "$envs" | tr '\n' ' ')"
        say "        the wrapper overrides both variables, so this is a warning, not a blocker"
    else
        ok "ibus-daemon ($pid) carries no HUNMIN_* — a stray log path cannot divert this session"
    fi
else
    warn "no ibus-daemon found — is the session running?"
fi

say "=== 4. the bits a log needs"
[ -d "$DATA/layouts" ] && ok "layouts at $DATA/layouts" || bad "no layouts under $DATA — pass HUNMIN_TRACE_DATA=<dir>"
[ -d "$LOGDIR" ] && ok "log dir $LOGDIR ($(ls -1 "$LOGDIR"/key-log-*.jsonl 2>/dev/null | wc -l) file(s))" \
    || warn "no log dir yet at $LOGDIR (enable creates it)"
if command -v jq >/dev/null 2>&1; then
    ok "jq $(jq --version 2>/dev/null | cut -c1-16)"
else
    warn "no jq — the checker parses with python and prints the same verdict"
fi

say "=== 5. what to run"
cat <<EOF
  sudo $ROOT/tools/ibus-trace-enable.sh enable && ibus restart
    # then type 20-40 keys in any app, including ONE BackSpace and ONE space
  $ROOT/tools/personal-log-check.py --latest
  sudo $ROOT/tools/ibus-trace-enable.sh disable && ibus restart
EOF

if [ -f "$WRAPPER" ] && head -2 "$WRAPPER" | grep -q "hunmin trace wrapper" \
    && [ -d "$DATA/layouts" ]; then
    ready=1
fi
say ""
if [ "$ready" = 1 ]; then
    say "READY: the wrapper and data are in place; the log will carry meta.engine."
    exit 0
fi
say "NOT READY: run 'enable' above; that installs THIS build over the current engine."
exit 1
