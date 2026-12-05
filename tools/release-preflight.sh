#!/usr/bin/env bash
# release-preflight.sh — the checks a release must pass before it can tag.
#
# The release script asks this before step 3 (the annotated tag), so "the
# version is right everywhere" is a gate rather than a checklist item
# (docs/SPEC-RELEASE.md REL15, issue #374). It is safe to run any time: it
# reads, it does not write.
#
#   tools/release-preflight.sh
set -euo pipefail
cd "$(dirname "$0")/.."

version=$(python3 tools/version-strings-agree.py --print 2>/dev/null || \
         python tools/version-strings-agree.py --print)
echo "== version preflight for $version"
python3 tools/version-strings-agree.py 2>/dev/null || python tools/version-strings-agree.py

# An artefact built without .git records `unknown` by construction, and that is
# honest for a tarball/chroot build. A RELEASE, however, must be attributable:
# refuse to tag one whose build id is unknown or dirty. The check is on a file,
# not on the environment, so it also catches "the build ran from the wrong tree".
for header in build/generated/hunmin-build-id.h build-msvc/generated/hunmin-build-id.h; do
    [ -f "$header" ] || continue
    id=$(sed -n 's/^#define HUNMIN_BUILD_ID "\(.*\)"$/\1/p' "$header")
    case "$id" in
        ""|unknown)
            echo "FAIL $header: build id is '${id:-missing}'; a release must name a commit" >&2
            exit 1
            ;;
        *-dirty)
            echo "FAIL $header: build id is '$id'; tag only from a clean tree" >&2
            exit 1
            ;;
        *)
            echo "ok   $header: $id"
            ;;
    esac
done

echo "== preflight passed"
