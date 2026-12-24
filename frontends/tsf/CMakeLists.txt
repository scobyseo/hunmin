cmake_minimum_required(VERSION 3.20)
project(hunmin-tsf LANGUAGES C CXX)

# enable_testing() for the tier-F1 mock harness below: without it add_test
# registers nothing and `ctest --test-dir frontends/tsf/build-msvc` reports
# "No tests were found" on a standalone configure (measured).
include(CTest)

# The logging singleton's inline handles need C++17 (log.h).
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Sources are UTF-8 (comments carry Korean and em dashes). MSVC decodes in the
# active code page by default and emits C4819 for every TU that includes such a
# header; /utf-8 sets source AND execution charset. The top-level engine build
# already passes the same flag (CMakeLists.txt), so this keeps the standalone
# TSF configure equal to the packaged one.
if(MSVC)
  add_compile_options(/utf-8)
endif()

# Same option as the top-level CMakeLists.txt (issue #99): this directory is
# also configured standalone, where the top-level definition never runs —
# the packaging build passes it here too, so the standalone TIP build links
# the same static CRT the packaged engine lib was built with.
option(HUNMIN_MSVC_STATIC_RUNTIME "Link the MSVC CRT statically (/MT); the packaged TIP shape (issue #99)" OFF)
if(HUNMIN_MSVC_STATIC_RUNTIME AND MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

option(HUNMIN_TRACE "Build the opt-in personal key-log sink (default OFF)" OFF)
option(HUNMIN_SUGGESTION_RECORD "Build the FE25 candidate suggestion record (default OFF)" OFF)

# The build id header, generated at BUILD time (docs/trace-spec.md
# `meta.engine`, issue #374). Configured standalone too, so this directory
# carries its own copy rather than borrowing the root build's; the target name
# is distinct because this directory is ALSO added as a subdirectory of the
# root project on Windows, where `hunmin-build-id` already exists.
set(HUNMIN_TSF_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${HUNMIN_TSF_GENERATED_DIR})
add_custom_target(hunmin-tsf-build-id ALL
  COMMAND ${CMAKE_COMMAND}
          -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../..
          -DOUT=${HUNMIN_TSF_GENERATED_DIR}/hunmin-build-id.h
          -P ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/gen-build-id.cmake
  BYPRODUCTS ${HUNMIN_TSF_GENERATED_DIR}/hunmin-build-id.h
  COMMENT "Recording the source revision the TIP is built from")

add_library(hunmin-tsf MODULE
    src/dllmain.cpp
    src/tsf.cpp
    src/ids.cpp
    src/registration.cpp
    src/delivery.cpp
    src/candidates.cpp
    src/displayattr.cpp
    src/inputscope.cpp
    src/datadir.cpp
    src/composition.cpp
    src/keydispatch.cpp
    src/settingspath.cpp
    src/langbar.cpp
    src/keybinding.cpp
    src/config.cpp
    src/configchannel.cpp
    src/settings.cpp
    src/settingsrows.cpp
    src/settingsdialog.cpp
    src/settingslaunch.cpp
    src/settingsprovider.cpp
    src/candwindow.cpp
    ../common/session/hunmin_session.c
    ../common/candidate/candidate_select_keys.c
    ../common/config/hunmin_config.c
)
target_include_directories(hunmin-tsf PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/session
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/config)
if(HUNMIN_SUGGESTION_RECORD)
  target_sources(hunmin-tsf PRIVATE
      ../common/suggestion/suggestion.c
      ../common/suggestion/suggestion_schema.c
      ../common/suggestion/suggestion_engine_sink.c
      ../common/suggestion/suggestion_model.c
      ../common/suggestion/suggestion_nf.c
      ../common/suggestion/suggestion_key.c
      ../common/suggestion/suggestion_ring.c
      ../common/suggestion/suggestion_crypto.c
      ../common/suggestion/suggestion_hook.c)
  target_include_directories(hunmin-tsf PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/suggestion
      ${CMAKE_CURRENT_SOURCE_DIR}/../../libhunmin/src)
  target_compile_definitions(hunmin-tsf PRIVATE HUNMIN_SUGGESTION_RECORD=1 HUNMIN_SUGGESTION_ENGINE_SINK=1)
endif()

if(HUNMIN_TRACE)
  target_compile_definitions(hunmin-tsf PRIVATE HUNMIN_TRACE=1)
  # The one C/C++ trace writer (issue #374): a complete explicit escaper rather
  # than cJSON, because the TIP links whatever engine archive the build found
  # and MSVC's hunmin.dll does not export cJSON_*. This replaces the TIP's own
  # copy of the field set and the escaper.
  #
  # src/trace.cpp is the TIP's VALUE half (platform/layout/data, the session
  # clock, the judgement hand-over); trace_session.c is the state machine it
  # shares with IBus and fcitx5 (issue #374). The sink is compiled by
  # `tsf-trace-writer` (test/) in every configure, so this build flag is no
  # longer the only thing that compiles it.
  target_sources(hunmin-tsf PRIVATE
      src/trace.cpp
      ${CMAKE_CURRENT_SOURCE_DIR}/../common/trace/trace_session.c
      ${CMAKE_CURRENT_SOURCE_DIR}/../common/trace/trace_dialect.c)
  target_include_directories(hunmin-tsf PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/trace)
endif()

# Shared selection-key/config codec (no engine link; issue #71 kept): the
# WinUI settings exe P/Invokes this small codec for static format validation
# instead of carrying a private grammar parser (#498/FE26).
add_library(hunmin-tsf-codec SHARED
    ../common/candidate/candidate_select_keys.c
    ../common/config/hunmin_config.c
    src/codec_stub.c)
target_include_directories(hunmin-tsf-codec PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/candidate
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/config)
if(WIN32)
    set_target_properties(hunmin-tsf-codec PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE)
endif()

# Component TUs own their caches: the shell includes no .cpp and the
# components include no shell .cpp either (DIP + SAP, docs/
# REFACTOR-TSF-COMPONENTS.md). src/keybinding.cpp is a compiled TU whose
# GetKeyState source is ONE registered provider (keybinding.h,
# hunmin_tsf_keystate_register) - the seam the old per-TU
# #define GetKeyState macro carried.

if(NOT DEFINED ENV{HUNMIN_VS2022_ROOT})
  message(WARNING "HUNMIN_VS2022_ROOT is not set; set it to your Visual Studio 2022 BuildTools root (e.g. C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools)")
endif()

# Export registration helpers via DEF file eventually.
target_compile_definitions(hunmin-tsf PRIVATE UNICODE _UNICODE)
# CMAKE_CURRENT_SOURCE_DIR, not CMAKE_SOURCE_DIR: as a subdirectory of the
# top-level project the latter is the repo root and the engine include path
# would point one level too high (measured: the `builds` guard rebuilt the
# DLL and hit C1083 on hunmin.h).
target_include_directories(hunmin-tsf PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/candidate
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/config
    ${HUNMIN_TSF_GENERATED_DIR}
)
add_dependencies(hunmin-tsf hunmin-tsf-build-id)
# Link the engine statically (see the note in the top-level CMakeLists.txt).
# A TIP is loaded by its registry path alone: nothing sets a search path for
# its dependencies, and the DLL's own directory is not searched for them, so a
# shared libhunmin.dll resolves to ERROR_MOD_NOT_FOUND in every host process.
# The core is built from the repo root into build-msvc (MSVC, this frontend)
# or build (MinGW/POSIX); search every layout rather than assuming one name.
set(_HUNMIN_BUILD_ROOTS
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
    ${CMAKE_CURRENT_SOURCE_DIR}/../../build-msvc
    ${CMAKE_CURRENT_SOURCE_DIR}/../../build-msvc/Release
    ${CMAKE_CURRENT_SOURCE_DIR}/../../build-msvc/Debug
    ${CMAKE_CURRENT_SOURCE_DIR}/../../build
    ${CMAKE_CURRENT_SOURCE_DIR}/../../build/Release
    ${CMAKE_CURRENT_SOURCE_DIR}/../../build/Debug)
find_library(HUNMIN_STATIC_LIB
    NAMES hunmin_static hunmin_static.lib
    PATHS ${_HUNMIN_BUILD_ROOTS}
    NO_DEFAULT_PATH)
find_library(HUNMIN_LIB
    NAMES hunmin hunmin.lib
    PATHS ${_HUNMIN_BUILD_ROOTS}
    NO_DEFAULT_PATH)
if(HUNMIN_STATIC_LIB)
    set(HUNMIN_ENGINE_LIB ${HUNMIN_STATIC_LIB})
    # The TIP and its harness find the archive by path, not through the
    # hunmin_static target, so its PUBLIC HUNMIN_STATIC does not reach them.
    # Without this, hunmin.h declares the engine symbols dllimport and the
    # linker looks for __imp_ thunks the archive does not define.
    add_compile_definitions(HUNMIN_STATIC)
elseif(HUNMIN_LIB)
    message(WARNING "hunmin_static.lib not found; linking the shared engine, so "
                    "hunmin.dll must be resolvable at run time or the TIP will fail to load")
    set(HUNMIN_ENGINE_LIB ${HUNMIN_LIB})
else()
    # Skip, not fatal: a fresh top-level configure builds the core AFTER this
    # directory is processed, and the standalone flow builds the core first.
    # Absent-and-loud beats breaking every configure that happens to precede
    # the core build; reconfigure once hunmin_static exists.
    message(STATUS "libhunmin (.lib) not found: hunmin-tsf and its tier-F1 harness disabled; build the core first")
    return()
endif()
if(HUNMIN_SUGGESTION_RECORD)
  # Standalone/root TSF flagged builds must link an engine archive built with
  # -DHUNMIN_SUGGESTION_RECORD=ON; fail closed when the symbol is absent.
  find_program(HUNMIN_NM_TOOL NAMES llvm-nm nm)
  if(HUNMIN_NM_TOOL)
    execute_process(COMMAND ${HUNMIN_NM_TOOL} --defined-only ${HUNMIN_ENGINE_LIB}
      OUTPUT_VARIABLE _hunmin_engine_syms ERROR_QUIET RESULT_VARIABLE _nm_rc)
    if(_nm_rc EQUAL 0 AND NOT _hunmin_engine_syms MATCHES "hunmin_suggestion_ingest_new_with_key_source")
      message(FATAL_ERROR
        "HUNMIN_SUGGESTION_RECORD=ON requires an engine archive built with "
        "-DHUNMIN_SUGGESTION_RECORD=ON (selected ${HUNMIN_ENGINE_LIB} lacks "
        "hunmin_suggestion_ingest_new_with_key_source). Rebuild the core with "
        "-DHUNMIN_SUGGESTION_RECORD=ON or pass the matching HUNMIN_STATIC_LIB.")
    endif()
  endif()
endif()
target_link_libraries(hunmin-tsf PRIVATE
    ${HUNMIN_ENGINE_LIB}
    ole32
    oleaut32
    user32
    imm32
)
# Use module definition file for explicit exports, and the icon resource
# (assets/README.md: provenance of hunmin.ico; MSVC's rc.exe compiles it,
# the resource lands as id 1 = the profile icon and the barbar button).
enable_language(RC)
target_sources(hunmin-tsf PRIVATE src/hunmin-tsf.rc)
set_target_properties(hunmin-tsf PROPERTIES
    SUFFIX ".dll"
    LINK_OPTIONS "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/src/hunmin-tsf.def")

# Stage the engine data next to the DLL (issue #66, data-loading half). The
# adapter resolves data from <module>\data before the repo-climb fallback
# (hunmin_ctx_from_module), so the shipped shape — a registered TIP with its
# data beside it — is exactly what this build must produce. Without the
# staging, the DLL found data only inside a checkout, four directories up.
add_custom_command(TARGET hunmin-tsf POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/../../libhunmin/data"
            "$<TARGET_FILE_DIR:hunmin-tsf>/data"
    # Candidate data is staged when committed under libhunmin/data/candidate
    # with its LICENSE.md/meta.json attribution and terms (AI Hub part of B11
    # resolved by the 2026-12-21 ruling, DESIGN-CANDIDATE-MODEL.md §4.1; raw
    # originals must not be redistributed). Absent artifact -> nothing staged.
    COMMENT "Staging libhunmin/data next to hunmin-tsf.dll")

# Tier F1: the mock-TSF harness (issue #80) drives the adapter above over
# in-memory COM doubles and needs no DLL, registry or window. MSVC builds
# it; a POSIX or non-MSVC configure of this directory registers nothing.
# enable_testing() must stand here: configured standalone (the documented
# flow, tools/build-msvc.bat) nothing above this directory enables CTest,
# and without it every add_test below is a silent no-op — ctest reported
# "No tests were found" while the harness itself built fine (measured
# 2026-10-17, this host).
if(WIN32 AND MSVC)
  enable_testing()
  # GoogleTest via FetchContent, mirroring the top-level block (issue #109):
  # the migration moved tsf-test onto GTest::gtest_main, whose target only
  # the top-level configure used to declare -- the standalone configure (the
  # installer's build shape, tools/build-windows-installer.sh) then failed
  # with "GTest::gtest_main ... was not found" (measured 2026-10-20, issue
  # #99). Gated on BUILD_TESTING alone: the gtest target is the test
  # framework itself, while Python3_FOUND (the top-level guard) decides only
  # the trace-loop registrations inside test/. Same offline escape hatch.
  if(BUILD_TESTING)
    include(FetchContent)
    FetchContent_Declare(googletest
      GIT_REPOSITORY https://github.com/google/googletest.git
      GIT_TAG        v1.17.0
      GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(googletest)
    # The harness targets require GTest::gtest_main, declared only above.
    # With BUILD_TESTING=OFF (the root static-engine configure) they must
    # not be added at all, or that configure fails at generate time.
    add_subdirectory(test)
  endif()
endif()
