# SPDX-License-Identifier: LGPL-2.1-or-later
#
# gen-build-id.cmake — write hunmin-build-id.h from the source revision.
#
# Run at BUILD time by an always-run custom target, not configure time:
# a configure-time value lies after `git checkout`, and a dirty build that
# claims a clean sha lies about its content (docs/trace-spec.md `meta`, issue
# #374). The value is the one question a personal key log must answer about
# itself -- "which build wrote me?" -- and it must be honest when it cannot:
# a build with no .git (deb, MinGW, chroot) says `unknown`, never a guess.
#
# Arguments (all required):
#   -DSRC_DIR=<repo root>   where to ask git
#   -DOUT=<header path>     what to write (written only when the content changed,
#                           so an unchanged sha does not rebuild every trace TU)
#
# Manual run:  cmake -DSRC_DIR=. -DOUT=/tmp/hunmin-build-id.h -P tools/gen-build-id.cmake

if(NOT DEFINED SRC_DIR OR NOT DEFINED OUT)
  message(FATAL_ERROR "gen-build-id.cmake needs -DSRC_DIR=<repo> -DOUT=<header>")
endif()

execute_process(
  COMMAND git rev-parse --verify HEAD
  WORKING_DIRECTORY "${SRC_DIR}"
  RESULT_VARIABLE _git_rc
  OUTPUT_VARIABLE _sha
  ERROR_QUIET
  OUTPUT_STRIP_TRAILING_WHITESPACE)

set(_id "unknown")
if(_git_rc EQUAL 0 AND _sha MATCHES "^[0-9a-fA-F]+$")
  # Tracked modifications only: an untracked file does not change the content
  # of the build, and build directories are ignored anyway. This is the same
  # notion as `git describe --dirty`.
  execute_process(
    COMMAND git status --porcelain --untracked-files=no
    WORKING_DIRECTORY "${SRC_DIR}"
    RESULT_VARIABLE _status_rc
    OUTPUT_VARIABLE _dirty
    ERROR_QUIET)
  if(_status_rc EQUAL 0 AND _dirty STREQUAL "")
    set(_id "${_sha}")
  else()
    set(_id "${_sha}-dirty")
  endif()
endif()

set(_content "/* Generated at build time by tools/gen-build-id.cmake -- do not edit.
 * The source revision the binaries were built from: a commit sha, <sha>-dirty
 * when the worktree had tracked modifications, or the literal unknown when
 * there is no .git (deb/Mingw/chroot builds). docs/trace-spec.md, issue #374. */
#ifndef HUNMIN_BUILD_ID_H
#define HUNMIN_BUILD_ID_H
#define HUNMIN_BUILD_ID \"${_id}\"
#endif
")

get_filename_component(_out_dir "${OUT}" DIRECTORY)
file(MAKE_DIRECTORY "${_out_dir}")
set(_tmp "${OUT}.tmp")
file(WRITE "${_tmp}" "${_content}")
execute_process(COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_tmp}" "${OUT}")
file(REMOVE "${_tmp}")
message(STATUS "hunmin build id: ${_id}")
