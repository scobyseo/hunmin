#!/usr/bin/env bash
# Build libhunmin for one Android ABI, and print where the .so landed.
#
#   tools/build-android.sh arm64-v8a [api]        # a real device
#   tools/build-android.sh x86_64 [api]           # the emulator in docs/ENVIRONMENT.md
#
# Deliberately not in CMake: CMAKE_TOOLCHAIN_FILE is honoured on the first
# configure only, so a second ABI in the same build dir would keep the first
# ABI's compiler while producing a library named after the second. One dir per
# ABI, created here, is the only way to make that mistake impossible.
#
# BUILD_TESTING=OFF and HUNMIN_FCITX5=OFF are not optimisations. Both subtrees
# add_test()/add_library() calls that expect a host: the fcitx5 addon needs
# Fcitx5Core's cmake package and links libc++, and the tier A/B goldens would
# register hunmin-sim, which is a host binary with no business in an APK.
set -euo pipefail

ABI="${1:?usage: build-android.sh <abi> [api] [--suggestion-record]}"
shift || true
API="24"
SUGGESTION_FLAG="${HUNMIN_SUGGESTION_RECORD:-0}"
for arg in "$@"; do
  case "$arg" in
    --suggestion-record) SUGGESTION_FLAG=1 ;;
    [0-9]*) API="$arg" ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done
case "$SUGGESTION_FLAG" in
  1|on|ON|true|TRUE) SUGGESTION_ON=1 ;;
  *) SUGGESTION_ON=0 ;;
esac
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# cmake/ninja are native Windows programs on an MSYS host and cannot read
# /c/... paths; cygpath -m gives the C:/... form they require. No-op elsewhere.
command -v cygpath >/dev/null 2>&1 && ROOT="$(cygpath -m "$ROOT")"

: "${ANDROID_NDK:?export ANDROID_NDK=~/Android/Sdk/ndk/27.3.13750724}"
export ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"

# dpkg-buildpackage exports host distro hardening flags. They are cached by the
# first Android configure, but NDK clang rejects x86-only -fcf-protection. Keep
# those flags on the host package build; this child configures for Android.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS

if [ "$SUGGESTION_ON" = "1" ]; then
  OUT="$ROOT/build-android-suggestion/$ABI"
  SUGGESTION_CMAKE="-DHUNMIN_SUGGESTION_RECORD=ON"
else
  OUT="$ROOT/build-android/$ABI"
  SUGGESTION_CMAKE="-DHUNMIN_SUGGESTION_RECORD=OFF"
fi
cmake -S "$ROOT" -B "$OUT" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/android.toolchain.cmake" \
  -DANDROID_NDK="$ANDROID_NDK" \
  -DANDROID_ABI="$ABI" \
  -DANDROID_PLATFORM="android-$API" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DBUILD_TESTING=OFF \
  -DHUNMIN_FCITX5=OFF \
  "$SUGGESTION_CMAKE" >/dev/null
cmake --build "$OUT" --target hunmin hunmin-sim

# Proof it is the right machine, not just a file with a plausible name. readelf
# is host binutils and reads any ELF; llvm-readelf ships with the NDK.
READELF="$(cd "$ANDROID_NDK/toolchains/llvm/prebuilt" && for tag in windows-x86_64 linux-x86_64 darwin-x86_64; do
  [ -d "$tag" ] && { echo "$ANDROID_NDK/toolchains/llvm/prebuilt/$tag/bin/llvm-readelf"; break; }
done)"
SO="$OUT/jniLibs/$ABI/libhunmin.so"
"$READELF" -h "$SO" | sed -n 's/^ *Machine: */  machine: /p'
"$READELF" -d "$SO" | sed -n 's/^ *\(NEEDED\|SONAME\).*/  &/p'
printf '  size: %s bytes\n' "$(stat -c %s "$SO")"
echo "  -> $SO"