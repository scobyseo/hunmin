#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Issue #352 (KP19): the DEVICE round for a 한/영 toggle's origin.
#
#   tools/android-toast-origin-check.sh [apk]
#
# Exit 0 pass, 1 fail, 77 skip (no device). Environment-bound, not a ctest:
# tier E2's shared rounds stay in tools/android-e2e.sh, and this one measures
# the focus rebind that only a real IME window can show.
#
# The assertion is the UI sink's session count, read from the app's own file:
# every onStartInput with tracing on appends `meta ... "resumed": true`, so a
# new line after a tap means the editor was rebound. Logcat's ActivityTaskManager
# line for OverlayActivity is the second half: a UI tap must not start the
# toast Activity, while the physical key still must.
#
# HUNMIN_OBSERVE_ONLY=1 prints the same counts without asserting, for an A/B
# against a pre-fix APK (the measured pre-fix keypad tap appends a meta line).
# HUNMIN_PRESERVE_DEVICE=1 is the daily-driver mode: no prefs wipe, no default-IME
# or keyboard-opt-in change; it installs the test fixture and requires the
# default IME to already be hunmin.
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ADB="${ADB:-adb}"
PKG="org.hunmin.ime"
SVC="$PKG/.HunminInputMethodService"
EDITOR="org.hunmin.testeditor"
EDITOR_ACTIVITY="$EDITOR/.EditorActivity"
EDITOR_ID="$EDITOR:id/editor"
TRACE="/data/data/$PKG/files/ui.trace"
APK="${1:-$(find "$ROOT/frontends/android/app/build/outputs/apk/debug" \
  -maxdepth 1 -name 'hunmin-*.apk' -print -quit 2>/dev/null)}"

fail() { echo "FAIL: $*" >&2; exit 1; }
skip() { echo "skip: $*" >&2; exit 77; }
observing() { [ "${HUNMIN_OBSERVE_ONLY:-0}" = 1 ]; }
preserving() { [ "${HUNMIN_PRESERVE_DEVICE:-0}" = 1 ]; }

command -v "$ADB" >/dev/null 2>&1 || skip "no adb on PATH"
"$ADB" devices | awk 'NR > 1 && $2 == "device" { found = 1 } END { exit !found }' \
  || skip "no device attached"
[ -f "$APK" ] || fail "no debug APK (build frontends/android first, or pass one)"

expect_equal() { # expect_equal <what> <got> <want>
  if [ "$2" = "$3" ]; then
    echo "ok: $1 ($2)"
  elif observing; then
    echo "observe: $1 got=$2 want=$3"
  else
    fail "$1: got '$2', expected '$3'"
  fi
}
expect_changed() { # expect_changed <what> <got> <before>
  if [ "$2" = unknown ] || [ "$3" = unknown ]; then
    if observing; then
      echo "observe: $1 got=$2 before=$3 (no readable mode)"
    else
      fail "$1: no readable mode (got '$2', before '$3')"
    fi
  elif [ "$2" != "$3" ]; then
    echo "ok: $1 ($3 -> $2)"
  elif observing; then
    echo "observe: $1 stayed '$2' (before '$3')"
  else
    fail "$1 did not change from '$3'"
  fi
}
expect_gt() { # expect_gt <what> <got> <floor>
  if [ "$2" -gt "$3" ]; then
    echo "ok: $1 ($2 > $3)"
  elif observing; then
    echo "observe: $1 got=$2 want>$3"
  else
    fail "$1: got '$2', expected more than '$3'"
  fi
}

parse_bounds() { printf '%s' "$1" | grep -o '[0-9][0-9]*' | tr '\n' ' '; }
dump_ui() { # dump_ui <remote-path> -> the hierarchy on stdout
  local dump
  for _ in 1 2 3 4 5; do
    "$ADB" shell uiautomator dump --windows "$1" >/dev/null 2>&1 || true
    dump="$("$ADB" shell cat "$1" 2>/dev/null || true)"
    [ -n "$dump" ] && [ "${#dump}" -gt 200 ] && { printf '%s' "$dump"; return 0; }
    sleep 1
  done
  fail "no non-empty uiautomator dump at $1"
}
tap_desc() { # tap_desc <content-desc>
  local desc="$1" node bounds nums x1 y1 x2 y2
  node="$(dump_ui /sdcard/352-ui.xml | tr '>' '\n' \
    | grep -F "content-desc=\"$desc\"" | head -1 || true)"
  [ -n "$node" ] || fail "no node with content-desc '$desc' in the IME view"
  bounds="$(printf '%s' "$node" \
    | grep -o 'bounds=..[0-9]*,[0-9]*..[0-9]*,[0-9]*..' | head -1 || true)"
  [ -n "$bounds" ] || fail "node '$desc' has no bounds"
  nums="$(parse_bounds "$bounds")"
  read -r x1 y1 x2 y2 <<<"$nums"
  [ -n "${x2:-}" ] && [ -n "${y2:-}" ] || fail "cannot parse bounds for '$desc'"
  "$ADB" shell input tap "$(((x1 + x2) / 2))" "$(((y1 + y2) / 2))" >/dev/null
  sleep 1
}
current_mode() {
  # A toast Activity takes the IME view off the dump for a moment, so the
  # hardware half retries rather than reading an absent view as a mode change.
  local dump
  for _ in 1 2 3 4 5 6; do
    "$ADB" shell uiautomator dump --windows /sdcard/352-mode.xml >/dev/null 2>&1 || true
    dump="$("$ADB" shell cat /sdcard/352-mode.xml 2>/dev/null || true)"
    if printf '%s' "$dump" | tr '>' '\n' \
        | grep -E '(text="한"|content-desc="한글 입력")' | grep -q 'selected="true"'; then
      echo 한; return
    fi
    if printf '%s' "$dump" | tr '>' '\n' \
        | grep -E '(text="영"|content-desc="영문 입력")' | grep -q 'selected="true"'; then
      echo 영; return
    fi
    sleep 1
  done
  echo unknown
}
q_label() {
  local dump
  dump="$(dump_ui /sdcard/352-q.xml)"
  printf '%s' "$dump" | tr '>' '\n' \
    | awk '/content-desc="key:q"/{f=1} f && /android.widget.TextView/{print; exit}' \
    | grep -o 'text="[^"]*"' | head -1 || true
}
resumed_count() {
  "$ADB" shell run-as "$PKG" cat "$TRACE" 2>/dev/null \
    | grep -c '"resumed": true' || true
}
overlay_starts() {
  "$ADB" logcat -d -s ActivityTaskManager:I 2>/dev/null \
    | grep -c 'START.*org.hunmin.ime/.OverlayActivity' || true
}

echo "installing $APK"
"$ADB" install -r "$APK" >/dev/null || fail "adb install failed"
trap '"$ADB" shell am broadcast -a org.hunmin.ime.TRACE -f 0x20 \
    --es op disable "$PKG" >/dev/null 2>&1 || true' EXIT

if preserving; then
  # Daily-driver mode: never wipe the IME's prefs, never change the default
  # IME or the physical-keyboard opt-in. The fixture is a separate test-only
  # app, so installing it does not touch the maintainer's IME settings.
  FIXTURE="$ROOT/frontends/android/testeditor/build/outputs/apk/debug/testeditor-debug.apk"
  [ -f "$FIXTURE" ] || fail "fixture APK not built: $FIXTURE"
  "$ADB" install -r "$FIXTURE" >/dev/null || fail "fixture install failed"
  CURRENT_IME="$("$ADB" shell settings get secure default_input_method 2>/dev/null | tr -d '\r')"
  [ "$CURRENT_IME" = "$SVC" ] \
    || fail "default IME is '$CURRENT_IME'; refusing to change it"
  echo "preserving device state; default IME already hunmin"
else
  "$ADB" shell am force-stop "$PKG" >/dev/null 2>&1 || true
  "$ADB" shell run-as "$PKG" rm -f shared_prefs/hunmin.xml \
    shared_prefs/hunmin_keys.xml >/dev/null 2>&1 || true
  "$ADB" shell ime set "$SVC" >/dev/null 2>&1 || fail "cannot enable hunmin"
  "$ADB" shell settings put secure show_ime_with_hard_keyboard 1 >/dev/null 2>&1 || true
fi
"$ADB" shell am broadcast -a org.hunmin.ime.TRACE -f 0x20 \
  --es op enable --es case 352-ui-toggle "$PKG" >/dev/null 2>&1 || true
"$ADB" shell am start -n "$EDITOR_ACTIVITY" >/dev/null 2>&1 || fail "cannot start the editor"
sleep 2

EDITOR_DUMP="$(dump_ui /sdcard/352-editor.xml)"
EDITOR_NODE="$(printf '%s' "$EDITOR_DUMP" | tr '>' '\n' \
  | grep -F "resource-id=\"$EDITOR_ID\"" | head -1 || true)"
[ -n "$EDITOR_NODE" ] || fail "the editor node is not in the hierarchy"
BOUNDS="$(printf '%s' "$EDITOR_NODE" | grep -o 'bounds="[^"]*"' | head -1 | tr -d '"')"
read -r x1 y1 x2 y2 <<<"$(parse_bounds "$BOUNDS")"
"$ADB" shell input tap "$(((x1 + x2) / 2))" "$(((y1 + y2) / 2))" >/dev/null
sleep 1

TRACE_TEXT="$("$ADB" shell run-as "$PKG" cat "$TRACE" 2>/dev/null || true)"
case "$TRACE_TEXT" in
  *'"case": "352-ui-toggle"'*) : ;;
  *) fail "the UI trace did not open for this round" ;;
esac
MODE0="$(current_mode)"
[ "$MODE0" = 한 ] || [ "$MODE0" = 영 ] || fail "no mode is selected in the IME view"
Q0="$(q_label)"
R0="$(resumed_count)"
expect_gt "trace resumed after focus" "$R0" 0
echo "after focus: mode=$MODE0 q=$Q0 meta-resumed=$R0"

"$ADB" logcat -c >/dev/null 2>&1 || true
O0="$(overlay_starts)"
tap_desc 'fn:language-toggle'
MODE1="$(current_mode)"; Q1="$(q_label)"; R1="$(resumed_count)"; O1="$(overlay_starts)"
echo "keypad tap: mode=$MODE1 q=$Q1 meta-resumed=$R1 overlay-starts=$O1"
expect_changed "keypad mode" "$MODE1" "$MODE0"
expect_changed "keypad keycap label" "$Q1" "$Q0"
expect_equal "keypad did not rebind the IME" "$R1" "$R0"
expect_equal "keypad did not start OverlayActivity" "$O1" "$O0"

MODE0="$MODE1"; Q0="$Q1"; R0="$R1"; O0="$O1"
"$ADB" logcat -c >/dev/null 2>&1 || true
tap_desc '한/영 전환'
MODE1="$(current_mode)"; Q1="$(q_label)"; R1="$(resumed_count)"; O1="$(overlay_starts)"
echo "strip tap: mode=$MODE1 q=$Q1 meta-resumed=$R1 overlay-starts=$O1"
expect_changed "strip mode" "$MODE1" "$MODE0"
expect_changed "strip keycap label" "$Q1" "$Q0"
expect_equal "strip did not rebind the IME" "$R1" "$R0"
expect_equal "strip did not start OverlayActivity" "$O1" "$O0"

MODE0="$MODE1"
"$ADB" logcat -c >/dev/null 2>&1 || true
O0="$(overlay_starts)"
"$ADB" shell input keyevent 218 >/dev/null 2>&1 # KANA: Samsung's physical 한/영 key
sleep 1
MODE1="$(current_mode)"; O1="$(overlay_starts)"
echo "hardware key: mode=$MODE1 meta-resumed=$(resumed_count) overlay-starts=$O1"
expect_changed "hardware mode" "$MODE1" "$MODE0"
expect_gt "hardware key still shows the toast" "$O1" "$O0"

TRACE_TEXT="$("$ADB" shell run-as "$PKG" cat "$TRACE" 2>/dev/null || true)"
case "$TRACE_TEXT" in
  *'"key": "language-toggle"'*) echo "ok: the UI sink saw the keypad toggle" ;;
  *) fail "the UI sink did not record a language-toggle gesture" ;;
esac
observing || echo "PASS: #352 — UI toggles kept the IME view; the hardware toast survives"
