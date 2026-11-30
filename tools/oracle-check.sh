#!/bin/sh
# On-demand libhangul parity check (issue #335).
#
# libhangul is the engine's parity oracle, but it is not a build dependency: the
# default configure neither finds it nor registers a test that needs it
# (-DHUNMIN_LIBHANGUL_ORACLE=ON turns the oracle build on). This script is how
# the oracle is run -- at a release/milestone boundary, and whenever a change
# touches the composition path (libhunmin/src/tables.c, expr.c, ic.c, or
# libhunmin/data/layouts/). docs/TESTING.md "Tier A" carries the rationale.
#
#   tools/oracle-check.sh <prefix-or-build-dir>
#
# <prefix-or-build-dir> is wherever `libhangul.pc` is: an install prefix
# (`/usr`, `~/libhangul-0.2.0/out`), an in-tree autotools build directory
# (libhangul.pc sits at its top level), or the .pc file itself. PKG_CONFIG_PATH
# is pointed at it for the throwaway configure only.
#
# WHAT IT DOES NOT DO: it never rewrites tests/golden/*.jsonl. A diff between
# the frozen corpora and what this libhangul produces is a finding -- the
# maintainer decides whether the oracle moved or the engine did. This script
# fails on it, records it in tests/golden/oracle-check.json, and stops.
#
# The report is `tests/golden/oracle-check.json` (override with HUNMIN_ORACLE_REPORT).
# It is a RUN REPORT -- one host's date, oracle version, upstream tag and result --
# not a source artefact, so .gitignore excludes it and a run must not dirty the
# tree. Nothing reads it back; it is there for a reviewer at the milestone
# boundary the run belongs to.
#
# Exit: 0 the oracle reproduced the goldens; 1 a difference or a failed test;
# 2 bad input (no libhangul.pc, no such directory).
set -eu

SRC=$(cd "$(dirname "$0")/.." && pwd)
BUILD=${HUNMIN_ORACLE_BUILD:-$SRC/build-oracle}
REPORT=${HUNMIN_ORACLE_REPORT:-$SRC/tests/golden/oracle-check.json}
LOG=$BUILD/oracle-check.log

usage() {
  echo "usage: $0 <prefix-or-build-dir>" >&2
  echo "  <prefix-or-build-dir> holds libhangul.pc (/usr, a libhangul build dir, or the .pc itself)" >&2
  echo "  HUNMIN_ORACLE_BUILD overrides the build directory (default: \$SRC/build-oracle)" >&2
  echo "  HUNMIN_ORACLE_REPORT overrides the report path (default: tests/golden/oracle-check.json," >&2
  echo "    which is gitignored: it is a run report, not a source artefact)" >&2
}

ORACLE=${1:-}
case "$ORACLE" in
  ''|-h|--help) usage; [ -n "$ORACLE" ] || exit 2; exit 0 ;;
esac
[ -e "$ORACLE" ] || { echo "oracle-check: no such path: $ORACLE" >&2; exit 2; }

# Where libhangul.pc lives: the argument itself, its pkgconfig subdirectories,
# or the file named directly.
PCDIR=
if [ -f "$ORACLE" ]; then
  PCDIR=$(dirname "$ORACLE")
else
  # `lib/*/pkgconfig` is the multiarch layout (/usr/lib/x86_64-linux-gnu/pkgconfig).
  for cand in "$ORACLE" "$ORACLE/lib/pkgconfig" "$ORACLE/lib64/pkgconfig" \
              "$ORACLE"/lib/*/pkgconfig "$ORACLE/pkgconfig"; do
    if [ -f "$cand/libhangul.pc" ]; then PCDIR=$cand; break; fi
  done
fi
[ -n "$PCDIR" ] || {
  echo "oracle-check: no libhangul.pc under $ORACLE" >&2
  echo "  looked in it and in its lib, lib64, lib/* (multiarch) and pkgconfig subdirectories" >&2
  exit 2
}
PKG_CONFIG_PATH=$PCDIR${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}
export PKG_CONFIG_PATH
pkg-config --exists libhangul || {
  echo "oracle-check: pkg-config cannot resolve libhangul from $PCDIR" >&2
  exit 2
}
VERSION=$(pkg-config --modversion libhangul)

# The upstream tag is provenance, so it is collected when the prefix sits in a
# git work tree and reported as "unknown" when it does not (a distro package
# has no tag to read; the version above is then the whole answer).
TAG=unknown
if TOP=$(git -C "$PCDIR" rev-parse --show-toplevel 2>/dev/null); then
  TAG=$(git -C "$TOP" describe --tags --always 2>/dev/null || echo unknown)
fi

# A combined digest of the frozen corpora, taken before and after: this script
# refuses to be the thing that edited a golden.
goldens_digest() {
  ( cd "$SRC" && sha256sum tests/golden/ref-*.jsonl | sha256sum | cut -d' ' -f1 )
}
BEFORE=$(goldens_digest)

echo "oracle-check: libhangul $VERSION (tag: $TAG) from $PCDIR"
echo "oracle-check: configuring $BUILD with -DHUNMIN_LIBHANGUL_ORACLE=ON"
cmake -S "$SRC" -B "$BUILD" -G Ninja -DHUNMIN_LIBHANGUL_ORACLE=ON >/dev/null
cmake --build "$BUILD" -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

# The two entries exist only in this configuration, and an oracle run that
# registered nothing must not read as a pass.
REGISTERED=$(ctest --test-dir "$BUILD" -N -R '^(goldens-reproducible|parity-sweep)$' \
  | sed -n 's/^Total Tests: //p')
if [ "$REGISTERED" != "2" ]; then
  echo "oracle-check: FAIL -- $REGISTERED of 2 oracle tests registered in $BUILD" >&2
  exit 1
fi

RESULT=pass
DETAIL=""
echo "oracle-check: running goldens-reproducible + parity-sweep"
if ! ctest --test-dir "$BUILD" --output-on-failure -R '^(goldens-reproducible|parity-sweep)$' >"$LOG" 2>&1; then
  RESULT=fail
  DETAIL="ctest failed; see ${LOG#"$SRC"/}"
  sed -n '/The following tests FAILED/,$p' "$LOG" >&2 || true
fi

AFTER=$(goldens_digest)
if [ "$BEFORE" != "$AFTER" ]; then
  RESULT=fail
  DETAIL="${DETAIL:+$DETAIL; }tests/golden/ref-*.jsonl changed during the run"
  echo "oracle-check: FAIL -- the frozen corpora changed; restore them (git checkout)" >&2
fi
if ! python3 "$SRC/tools/golden-checksums.py" --check; then
  RESULT=fail
  DETAIL="${DETAIL:+$DETAIL; }golden-integrity failed"
fi

DATE=$(date -u +%Y-%m-%dT%H:%M:%SZ)
python3 - "$REPORT" "$DATE" "$VERSION" "$TAG" "$PCDIR" "$BUILD" "$RESULT" "$DETAIL" <<'PY'
import json
import sys
from pathlib import Path

report, date, version, tag, prefix, build, result, detail = sys.argv[1:9]
Path(report).write_text(
    json.dumps(
        {
            "date": date,
            "libhangul": {"version": version, "upstream_tag": tag, "pkgconfig": prefix},
            "build_dir": build,
            "tests": ["goldens-reproducible", "parity-sweep"],
            "result": result,
            "detail": detail,
            "note": "a non-empty detail is a finding for the maintainer; never edit a golden to match the oracle",
        },
        indent=2,
    )
    + "\n",
    encoding="utf-8",
)
PY

echo "oracle-check: $RESULT ($DATE) -- report: ${REPORT#"$SRC"/}"
[ "$RESULT" = pass ] || exit 1
