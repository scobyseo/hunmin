# Build system index. Rationale: docs/DESIGN-BUILD.md (bodies there, 1-line pointers here).
# The root is libraries, install, toolchains, frontend discovery, then test includes (issue #271).
# clangd needs a compilation database (gitignored).
cmake_minimum_required(VERSION 3.22)
project(hunmin LANGUAGES C VERSION 0.3.0)
# The version has ONE home: this project() line (docs/SPEC-RELEASE.md REL15,
# issue #374). Every other string -- hunmin_version_string(), debian/changelog,
# the Android versionName/versionCode, the Windows installer and the release
# script's tag/asset names -- is derived from it or refused by
# tools/version-strings-agree.py. The generated header is the C/C++ derivation.
set(HUNMIN_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${HUNMIN_GENERATED_DIR})
configure_file(libhunmin/include/hunmin-version.h.in ${HUNMIN_GENERATED_DIR}/hunmin-version.h @ONLY)
# The build id is the OTHER generated header, and it is written at BUILD time:
# a configure-time sha lies after `git checkout`, and a dirty build that claims
# a clean one lies about content (docs/trace-spec.md `meta.engine`, issue #374).
# The always-run target is ordered before the engine targets, and the script
# rewrites the header only when the value changed, so a normal rebuild is cheap.
add_custom_target(hunmin-build-id ALL
  COMMAND ${CMAKE_COMMAND}
          -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}
          -DOUT=${HUNMIN_GENERATED_DIR}/hunmin-build-id.h
          -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen-build-id.cmake
  BYPRODUCTS ${HUNMIN_GENERATED_DIR}/hunmin-build-id.h
  COMMENT "Recording the source revision the binaries are built from")
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
# MSVC exports via CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS; PE flags stay MinGW-only (DESIGN-BUILD.md).
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(GNUInstallDirs)
# Every .c/.h is UTF-8; /utf-8 keeps MSVC literals byte-correct (DESIGN-BUILD.md).
if(MSVC)
  add_compile_options(/std:c11 /W4 /utf-8)
else()
  add_compile_options(-Wall -Wextra)
endif()
option(BUILD_TESTING "" ON)
include(CTest)
include(FetchContent)
find_package(PkgConfig QUIET)
find_package(Python3 QUIET COMPONENTS Interpreter)
# Packaged TIP shape: static CRT so a clean image needs no VC redist (DESIGN-BUILD.md).
option(HUNMIN_MSVC_STATIC_RUNTIME "Link the MSVC CRT statically (/MT); the packaged TIP shape (issue #99)" OFF)
if(HUNMIN_MSVC_STATIC_RUNTIME AND MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
# The suggestion-record writer/key/ring/state are opt-in (FE25 / #428), like
# HUNMIN_TRACE: default builds carry no markers and create no files.
option(HUNMIN_SUGGESTION_RECORD "Build the opt-in candidate suggestion record and personal state (FE25)" OFF)
# One source list, shared for POSIX and static for the Windows TSF TIP (DESIGN-BUILD.md).
set(HUNMIN_CORE_SOURCES libhunmin/src/version.c libhunmin/src/tables.c libhunmin/src/schema_loader.c libhunmin/src/expr.c libhunmin/src/normalize.c libhunmin/src/ic.c libhunmin/src/buffered_preedit.c libhunmin/src/candidate.c libhunmin/src/candidate_tables.c libhunmin/src/wordset.c libhunmin/src/hangul_valid.c third_party/cJSON/cJSON.c)
if(HUNMIN_SUGGESTION_RECORD)
  list(APPEND HUNMIN_CORE_SOURCES libhunmin/src/suggestion_state.c libhunmin/src/suggestion_ingest.c frontends/common/suggestion/suggestion_crypto.c)
endif()
add_library(hunmin SHARED ${HUNMIN_CORE_SOURCES})
target_include_directories(hunmin PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include ${HUNMIN_GENERATED_DIR})
target_include_directories(hunmin PRIVATE third_party/cJSON libhunmin/src)
if(HUNMIN_SUGGESTION_RECORD)
  target_include_directories(hunmin PRIVATE frontends/common/suggestion)
  target_compile_definitions(hunmin PRIVATE HUNMIN_SUGGESTION_RECORD=1)
endif()
set_target_properties(hunmin PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION 0 POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(hunmin PRIVATE HUNMIN_BUILDING_DLL HUNMIN_DEFAULT_DATA_DIR=\"${CMAKE_INSTALL_FULL_DATADIR}/hunmin\")
if(NOT MSVC)
  target_link_libraries(hunmin PRIVATE m)
endif()
if(WIN32 AND NOT MSVC)
  target_link_options(hunmin PRIVATE -Wl,--export-all-symbols)
endif()
add_library(hunmin_static STATIC ${HUNMIN_CORE_SOURCES})
target_include_directories(hunmin_static PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include ${HUNMIN_GENERATED_DIR})
target_include_directories(hunmin_static PRIVATE third_party/cJSON libhunmin/src)
if(HUNMIN_SUGGESTION_RECORD)
  target_include_directories(hunmin_static PRIVATE frontends/common/suggestion)
  target_compile_definitions(hunmin_static PUBLIC HUNMIN_SUGGESTION_RECORD=1)
endif()
set_target_properties(hunmin_static PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(hunmin_static PUBLIC HUNMIN_STATIC)
target_compile_definitions(hunmin_static PRIVATE HUNMIN_DEFAULT_DATA_DIR=\"${CMAKE_INSTALL_FULL_DATADIR}/hunmin\")
if(NOT MSVC)
  target_link_libraries(hunmin_static PUBLIC m)
endif()
# Trace sinks include hunmin-build-id.h; headers are generated by a custom
# target, so the engine targets must wait for it (frontends link one of them).
add_dependencies(hunmin hunmin-build-id)
add_dependencies(hunmin_static hunmin-build-id)
install(FILES libhunmin/include/hunmin.h libhunmin/include/hunmin_suggestion_types.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
if(HUNMIN_SUGGESTION_RECORD)
  install(FILES libhunmin/include/hunmin_suggestion_ingest.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
endif()
# Header-only, platform-free contracts belong in the dev package. They add
# no ABI symbol; libhunmin itself stays a small runtime dependency.
install(FILES libhunmin/include/hunmin/editor_hint.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/hunmin)
# data, in two parts (see docs/DESIGN-BUILD.md#data-installs-as-two-components).
# Candidate data, when committed with its LICENSE.md/meta.json attribution, installs
# with the rest of the data (AI Hub part of B11 resolved 2026-12-21).
install(DIRECTORY libhunmin/data/ DESTINATION ${CMAKE_INSTALL_DATADIR}/hunmin COMPONENT data PATTERN "modes" EXCLUDE)
install(DIRECTORY libhunmin/data/modes/ DESTINATION ${CMAKE_INSTALL_DATADIR}/hunmin/modes COMPONENT modes-data)
# The libhangul reference oracle is ON DEMAND, not part of the default build
# (issue #335): a fresh checkout must configure, build and run its suite with no
# libhangul-dev installed. Turn it on with -DHUNMIN_LIBHANGUL_ORACLE=ON, or use
# tools/oracle-check.sh, which does exactly that in a separate build directory
# and records the oracle version beside the result. Rationale: docs/TESTING.md
# "Tier A" (parity is checked at a milestone boundary and on a composition-path
# change, not on every commit).
option(HUNMIN_LIBHANGUL_ORACLE "Build the libhangul reference harness and its parity tests" OFF)
set(HUNMIN_HAS_LIBHANGUL OFF)
if(HUNMIN_LIBHANGUL_ORACLE AND PkgConfig_FOUND)
  pkg_check_modules(LIBHANGUL QUIET IMPORTED_TARGET GLOBAL libhangul)
  if(LIBHANGUL_FOUND)
    add_executable(gen-golden-libhangul tools/gen-golden-libhangul.c)
    target_link_libraries(gen-golden-libhangul PRIVATE PkgConfig::LIBHANGUL)
    # The goldens record which libhangul produced them. 0.2.0 exports no version
    # symbol, so pkg-config's Version: field is the source (issue #335); asking
    # for the flag on and getting an unversioned oracle is a hard error, because
    # a provenance field that says "" is worse than the literal it replaced.
    if(NOT LIBHANGUL_VERSION)
      message(FATAL_ERROR "libhangul.pc carries no Version: cannot record golden provenance")
    endif()
    target_compile_definitions(gen-golden-libhangul PRIVATE HUNMIN_LIBHANGUL_VERSION="${LIBHANGUL_VERSION}")
    set(HUNMIN_HAS_LIBHANGUL ON)
  endif()
endif()
if(HUNMIN_LIBHANGUL_ORACLE AND NOT HUNMIN_HAS_LIBHANGUL)
  if(NOT PkgConfig_FOUND)
    message(FATAL_ERROR "HUNMIN_LIBHANGUL_ORACLE=ON but pkg-config was not found; the oracle is located through libhangul.pc")
  endif()
  message(FATAL_ERROR "HUNMIN_LIBHANGUL_ORACLE=ON but libhangul was not found (pkg-config: libhangul). Install libhangul-dev or point PKG_CONFIG_PATH at a libhangul build/prefix; the default configure does not need it")
endif()
# One shell for tests needing POSIX sh; Windows has no sh on PATH (DESIGN-BUILD.md).
find_program(HUNMIN_SH sh PATHS /bin /usr/bin HINTS "$ENV{ProgramFiles}/Git/usr/bin" "$ENV{ProgramFiles}/Git/bin")
# ...and one for the scripts written for bash specifically. Discovered HERE, not
# in the test file that happens to need it first: the test files are included in
# a fixed order and a later file cannot see a variable an earlier one never set
# (d3-expectation was registered as a bare .sh path and died at spawn on Windows
# with BAD_COMMAND, issue #399).
find_program(HUNMIN_BASH_EXECUTABLE NAMES bash HINTS "$ENV{ProgramFiles}/Git/bin" "$ENV{ProgramFiles}/Git/usr/bin")
if(HUNMIN_LIBHANGUL_ORACLE AND HUNMIN_HAS_LIBHANGUL AND HUNMIN_SH)
  add_custom_target(goldens COMMAND ${HUNMIN_SH} ${CMAKE_CURRENT_SOURCE_DIR}/tools/regen-goldens.sh ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
endif()
# hunmin-sim is plain C; tier-A goldens run through it, also under MSVC (issue #85).
add_executable(hunmin-sim tools/sim.c)
target_include_directories(hunmin-sim PRIVATE third_party/cJSON)
target_link_libraries(hunmin-sim PRIVATE hunmin)
# Rust helpers for evaluation tools (issue #408): modes replay and Hanja-prefix
# measurement. Loaded at runtime beside hunmin-sim; the two selfchecks exit 77
# naming cargo/hunmin-tools when this target was not built.
option(HUNMIN_BUILD_RUST_TOOLS "Build the Rust hunmin-tools helper when cargo is found" ON)
set(HUNMIN_TOOLS_BIN "")
if(HUNMIN_BUILD_RUST_TOOLS)
  find_program(CARGO_EXECUTABLE NAMES cargo cargo.exe HINTS
    "$ENV{CARGO_HOME}/bin" "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin")
  if(CARGO_EXECUTABLE)
    set(HUNMIN_TOOLS_BIN "${CMAKE_BINARY_DIR}/hunmin-tools${CMAKE_EXECUTABLE_SUFFIX}")
    set(HUNMIN_RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/rust-target")
    set(HUNMIN_RUST_SOURCES
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/native/Cargo.toml
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/native/Cargo.lock
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/native/src/main.rs
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/native/src/modes.rs
      ${CMAKE_CURRENT_SOURCE_DIR}/tools/native/src/hanja.rs)
    add_custom_command(
      OUTPUT "${HUNMIN_TOOLS_BIN}"
      COMMAND "${CARGO_EXECUTABLE}" build --release --locked
        --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/tools/native/Cargo.toml"
        --target-dir "${HUNMIN_RUST_TARGET_DIR}"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${HUNMIN_RUST_TARGET_DIR}/release/hunmin-tools${CMAKE_EXECUTABLE_SUFFIX}"
        "${HUNMIN_TOOLS_BIN}"
      DEPENDS ${HUNMIN_RUST_SOURCES}
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/tools/native"
      COMMENT "Building Rust hunmin-tools helper"
      VERBATIM)
    add_custom_target(hunmin-tools-native ALL DEPENDS "${HUNMIN_TOOLS_BIN}")
  else()
    message(STATUS "cargo not found: Rust hunmin-tools helper disabled (issue #408)")
  endif()
endif()
if(NOT MSVC)
  install(TARGETS hunmin hunmin-sim LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
else()
  install(TARGETS hunmin LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
# GoogleTest via FetchContent; INSTALL_GTEST OFF keeps the SDK out of the packages (DESIGN-BUILD.md).
if(BUILD_TESTING AND Python3_FOUND)
  enable_language(CXX)
  FetchContent_Declare(googletest GIT_REPOSITORY https://github.com/google/googletest.git GIT_TAG v1.17.0 GIT_SHALLOW TRUE)
  option(INSTALL_GTEST "Install the fetched GoogleTest SDK alongside hunmin" OFF)
  FetchContent_MakeAvailable(googletest)
  if(MINGW)
    set(HUNMIN_TEST_LINK_OPTS -static)
  endif()
endif()
# fcitx5 floor: Fcitx5Core >= 5.1.7 (DESIGN-BUILD.md); skipped when unavailable.
option(HUNMIN_FCITX5 "Build the fcitx5 addon" ON)
if(HUNMIN_FCITX5)
  find_package(Fcitx5Core 5.1.7 QUIET)
  find_package(Fcitx5Module QUIET COMPONENTS TestFrontend)
  if(Fcitx5Core_FOUND)
    add_subdirectory(frontends/fcitx5)
    set(HUNMIN_HAS_FCITX5 TRUE)
  else()
    message(STATUS "Fcitx5Core not found: fcitx5 addon disabled")
  endif()
endif()
# IBus floor: 1.5.26 is Ubuntu 22.04's own libibus (the target that ships this
# engine, wiki/decisions/2026-11-09-the-22-04-release-ships-ibus-only.md); the
# same sources build against 26.04's 1.5.34. Skipped when unavailable, like the
# fcitx5 addon below.
option(HUNMIN_IBUS "Build the IBus engine" ON)
if(HUNMIN_IBUS AND PkgConfig_FOUND)
  pkg_check_modules(IBUS QUIET IMPORTED_TARGET GLOBAL ibus-1.0>=1.5.26)
  if(IBUS_FOUND)
    add_subdirectory(frontends/ibus)
    set(HUNMIN_HAS_IBUS TRUE)
  else()
    message(STATUS "ibus-1.0 >= 1.5.26 not found: IBus engine disabled")
  endif()
endif()
# Windows TIP is MSVC-only; POSIX configures add nothing.
if(WIN32 AND MSVC)
  add_subdirectory(frontends/tsf)
endif()
# Tests: one file per coverage subject; bodies in cmake/Hunmin*.cmake (DESIGN-BUILD.md file-layout).
if(BUILD_TESTING)
  include(cmake/HunminTestHelpers.cmake)
  include(cmake/HunminLibhunminTests.cmake)
  include(cmake/HunminEngineTests.cmake)
  include(cmake/HunminDataTests.cmake)
  include(cmake/HunminConformanceTests.cmake)
  include(cmake/HunminFrontendTests.cmake)
  include(cmake/HunminAndroidTests.cmake)
  include(cmake/HunminProcessTests.cmake)
  include(cmake/HunminSuggestionTests.cmake)
  get_property(HUNMIN_TESTS DIRECTORY PROPERTY TESTS)
  if(HUNMIN_TESTS)
    set_tests_properties(${HUNMIN_TESTS} PROPERTIES ENVIRONMENT_MODIFICATION "PYTHONUTF8=set:1")
  endif()
endif()
