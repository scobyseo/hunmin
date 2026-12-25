# Desktop frontend integration (tier-D1/D2/D3). Rationale: docs/DESIGN-BUILD.md.
if(NOT BUILD_TESTING OR NOT Python3_FOUND)
  return()
endif()
hunmin_add_test(NAME frontend-invariants COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-frontend-invariants.py LABELS tier-D1)
# #498/FE26 shared frontend configuration model/dependency evaluator tests.
add_executable(frontend-config-model-test
    libhunmin/tests/frontend-config-model-test.cpp
    frontends/common/config/hunmin_config.c
    frontends/common/candidate/candidate_select_keys.c)
target_include_directories(frontend-config-model-test PRIVATE
    frontends/common/config
    frontends/common/candidate)
target_link_libraries(frontend-config-model-test PRIVATE hunmin GTest::gtest_main)
target_link_options(frontend-config-model-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
hunmin_add_test(NAME frontend-config-model COMMAND frontend-config-model-test LABELS tier-A)
set_tests_properties(frontend-config-model PROPERTIES COST 1.0)
# The shared pure decision now lives and is tested in libhunmin (tier A);
# each frontend lane pins only its own signal translation.
# The D3 runner's ibus-host text paths, pinned without a daemon (issue #325).
# tools/d3-expectation-test.sh extracts sim_keys / sim_layer_args /
# expected_text / inject_keys from tests/e2e/run-d3.sh and drives them against
# hunmin-sim, so the two defects that only a 22.04 + IBus runner could reveal --
# the {F9} token being truncated by a bash parameter expansion, and the word
# layer's trailing in-flight word being dropped from the expectation -- are
# caught on any host, in under a second, with no X server.
# Through the shell helper, not as a bare .sh path: Windows cannot spawn a
# shebang script (BAD_COMMAND, issue #399), and the helper runs it through bash
# there, or reports SKIP 77 when no bash exists.
hunmin_android_shell_command(HUNMIN_D3_EXPECTATION_COMMAND d3-expectation ${CMAKE_CURRENT_SOURCE_DIR}/tools/d3-expectation-test.sh $<TARGET_FILE:hunmin-sim> ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data)
hunmin_add_test(NAME d3-expectation COMMAND ${HUNMIN_D3_EXPECTATION_COMMAND} LABELS tier-D3 TIMEOUT 60 SKIP_RETURN_CODE 77)
if(HUNMIN_HAS_FCITX5)
  # HUNMIN_MUTATION_CACHE pins the sandbox to this tree's toolchain, not a foreign build*/CMakeCache.txt.
  hunmin_add_test(NAME frontend-mutations COMMAND ${CMAKE_COMMAND} -E env HUNMIN_MUTATION_STRATEGY=sandbox HUNMIN_MUTATION_CACHE=${CMAKE_CURRENT_BINARY_DIR}/CMakeCache.txt ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/frontend-mutations.py LABELS tier-D1 tier-D2 mutation slow TIMEOUT 900)
  set_tests_properties(frontend-mutations PROPERTIES COST 25.0)
endif()
find_package(X11)
find_program(PKG_CONFIG_EXECUTABLE pkg-config)
if(PKG_CONFIG_EXECUTABLE)
  execute_process(COMMAND ${PKG_CONFIG_EXECUTABLE} --variable=libdir Fcitx5Core OUTPUT_VARIABLE d3_libdir OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE d3_rc)
  execute_process(COMMAND ${PKG_CONFIG_EXECUTABLE} --variable=prefix Fcitx5Core OUTPUT_VARIABLE d3_prefix OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
if(d3_rc EQUAL 0 AND d3_libdir)
  set(d3_addon_dir "${d3_libdir}/fcitx5")
  set(d3_pkgdata_dir "${d3_prefix}/share/fcitx5")
endif()
if(X11_FOUND AND TARGET hunmin_addon AND EXISTS "${d3_addon_dir}" AND EXISTS "${d3_pkgdata_dir}")
  message(STATUS "D3: X11 + stock fcitx5 at ${d3_addon_dir}, ${d3_pkgdata_dir}")
  # dkit, not X11::X11: X11's XIM would silently answer locally (docs/D3-ROOT-CAUSE.md).
  add_executable(xim-harness tests/e2e/xim-harness.c)
  find_file(D3_IMDKIT_SO NAMES libxcb-imdkit.so.1 libxcb-imdkit.so HINTS ${d3_addon_dir} /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE} /usr/lib /usr/local/lib REQUIRED)
  find_file(D3_XCB_SO NAMES libxcb.so.1 libxcb.so HINTS /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE} /usr/lib /usr/local/lib REQUIRED)
  find_package(PkgConfig)
  if(PKG_CONFIG_FOUND)
    pkg_check_modules(D3_XKB xkbcommon)
  endif()
  target_link_libraries(xim-harness PRIVATE ${D3_IMDKIT_SO} ${D3_XCB_SO})
  if(D3_XKB_FOUND)
    target_include_directories(xim-harness PRIVATE ${D3_XKB_INCLUDE_DIRS})
    target_link_libraries(xim-harness PRIVATE ${D3_XKB_LIBRARIES})
    target_link_directories(xim-harness PRIVATE ${D3_XKB_LIBRARY_DIRS})
  else()
    message(WARNING "D3: xkbcommon not found; the XIM harness cannot resolve forwarded keys and D3 will not observe pass-through keys")
  endif()
  message(STATUS "D3: XIM harness links ${D3_IMDKIT_SO}")
  add_executable(testfcitx5d3 frontends/fcitx5/test/testfcitx5d3.cpp)
  target_link_libraries(testfcitx5d3 PRIVATE GTest::gtest_main)
  set(HUNMIN_D3_HEAD --run-d3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/run-d3.sh --sim $<TARGET_FILE:hunmin-sim> --data ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data)
  set(HUNMIN_D3_MID --typer ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/xtest-type.py --addon-dir ${CMAKE_BINARY_DIR}/fcitx5-addon --im-conf ${CMAKE_CURRENT_BINARY_DIR}/frontends/fcitx5/src/hunmin.conf --addon-conf ${CMAKE_CURRENT_BINARY_DIR}/frontends/fcitx5/src/hunmin-addon.conf --src ${CMAKE_CURRENT_SOURCE_DIR})
  set(HUNMIN_D3_FOOT --sys-addon-dir ${d3_addon_dir} --sys-pkgdatadir ${d3_pkgdata_dir})
  hunmin_add_test(NAME engine-d3-x11 COMMAND testfcitx5d3 --mode x11 ${HUNMIN_D3_HEAD} --harness $<TARGET_FILE:xim-harness> ${HUNMIN_D3_MID} --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases.tsv ${HUNMIN_D3_FOOT} LABELS tier-D3 slow SKIP_RETURN_CODE 77 TIMEOUT 300)
  foreach(gtkver 3 4)
    hunmin_add_test(NAME engine-d3-gtk${gtkver} COMMAND testfcitx5d3 --mode gtk${gtkver} --gtk-ver ${gtkver}.0 ${HUNMIN_D3_HEAD} --harness ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/gtk-harness.py ${HUNMIN_D3_MID} --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases.tsv ${HUNMIN_D3_FOOT} LABELS tier-D3 slow SKIP_RETURN_CODE 77 TIMEOUT 300)
  endforeach()
  hunmin_add_test(NAME engine-d3-edit COMMAND testfcitx5d3 --mode edit --edit-cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases-edit.tsv ${HUNMIN_D3_HEAD} --harness $<TARGET_FILE:xim-harness> ${HUNMIN_D3_MID} --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases.tsv ${HUNMIN_D3_FOOT} LABELS tier-D3 slow SKIP_RETURN_CODE 77 TIMEOUT 300)
  hunmin_add_test(NAME d3-reservation COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tools/d3-reservation-test.sh LABELS tier-D3 slow SKIP_RETURN_CODE 77 TIMEOUT 120)
  hunmin_add_test(NAME engine-d3-candidate COMMAND testfcitx5d3 --mode candidate ${HUNMIN_D3_HEAD} --harness $<TARGET_FILE:xim-harness> ${HUNMIN_D3_MID} --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases-candidate.tsv ${HUNMIN_D3_FOOT} LABELS tier-D3 slow SKIP_RETURN_CODE 77 TIMEOUT 300)
else()
  message(STATUS "D3: skipped (X11=${X11_FOUND}, pkg-config=${PKG_CONFIG_EXECUTABLE})")
endif()

# IBus full-stack D3 (issue #292): the 22.04 release's only frontend gets the
# same real-daemon + real-client run as fcitx5. The runner, the case file, the
# hunmin-sim oracle and the GTK client are shared with engine-d3-x11/gtk3;
# HUNMIN_D3_HOST=ibus switches only the daemon setup, the readiness gate and
# the expected GTK immodule. The fcitx5-only positional arguments are still
# supplied (the runner ignores them in ibus mode) so one runner serves both.
# No gtest wrapper: ctest's SKIP_RETURN_CODE already turns the runner's 77
# (missing Xvfb / ibus-gtk / gi) into a skip, which is what the fcitx5 wrapper
# exists to do and is a ctest property here.
if(HUNMIN_HAS_IBUS AND X11_FOUND)
  # The IBus D3 engine must read the BUILD schema, not whatever a host has
  # installed: a stale packaged schema missing a newer key aborts the engine
  # at init (measured 2026-12-22 on IBus 1.5.34, issue #479), while a host
  # with no schema at all silently runs layer defaults. The unit lanes already
  # set GSETTINGS_SCHEMA_DIR to the build tree; the D3 lanes do the same so
  # the daemon and its spawned engine see the same storage contract.
  set(HUNMIN_D3_IBUS_SCHEMA_ENV "GSETTINGS_SCHEMA_DIR=${CMAKE_CURRENT_BINARY_DIR}/frontends/ibus/glib-2.0/schemas")
  hunmin_add_test(NAME engine-d3-ibus
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/run-d3.sh
      $<TARGET_FILE:hunmin-sim> ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/gtk-harness.py
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/xtest-type.py
      ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}
      ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases.tsv
      ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}
    ENVIRONMENT "HUNMIN_D3_HOST=ibus;HUNMIN_D3_CLIENT=gtk;${HUNMIN_D3_IBUS_SCHEMA_ENV};HUNMIN_D3_IBUS_ENGINE=$<TARGET_FILE:hunmin-ibus>;HUNMIN_D3_IBUS_COMPONENT=${CMAKE_CURRENT_BINARY_DIR}/frontends/ibus/hunmin.xml"
    LABELS tier-D3 slow SKIP_RETURN_CODE 77 TIMEOUT 300)
  # The EDIT case family (issue #316): backspace mid-word, word boundaries,
  # the mode-toggle boundary and the F9 candidate path, through the real
  # daemon. Same cases-edit.tsv the fcitx5 edit lane runs, same hunmin-sim
  # oracle (--layer word for this frontend). The client is GTK, the path
  # issue #292 measured: IBus's XIM server was probed and found to commit a
  # stale preedit snapshot beside the real commit (and to route a teardown
  # flush into the next case's client), so its COMMIT stream is not the
  # shared oracle's shape -- docs/TESTING.md records the measurement.
  hunmin_add_test(NAME engine-d3-ibus-edit
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/run-d3.sh
      $<TARGET_FILE:hunmin-sim> ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/gtk-harness.py
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/xtest-type.py
      ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}
      ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases.tsv
      ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}
    ENVIRONMENT "HUNMIN_D3_HOST=ibus;HUNMIN_D3_CLIENT=gtk;${HUNMIN_D3_IBUS_SCHEMA_ENV};HUNMIN_D3_EDIT_CASES=${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases-edit.tsv;HUNMIN_D3_IBUS_ENGINE=$<TARGET_FILE:hunmin-ibus>;HUNMIN_D3_IBUS_COMPONENT=${CMAKE_CURRENT_BINARY_DIR}/frontends/ibus/hunmin.xml"
    LABELS tier-D3 slow SKIP_RETURN_CODE 77 TIMEOUT 300)
  # The CANDIDATE case family (issue #316): the same cases-candidate.tsv, with
  # the difference this frontend's design records -- IBus publishes the HOST's
  # lookup table, so there is no own window to draw and the fcitx5 geometry
  # gate does not apply. The lane asserts the daemon and engine survive the F9
  # path and the expected commits reach the client; the table's page size and
  # contents are engine-d2-ibus-ui's assertion.
  hunmin_add_test(NAME engine-d3-ibus-candidate
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/run-d3.sh
      $<TARGET_FILE:hunmin-sim> ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/gtk-harness.py
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/xtest-type.py
      ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}
      ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e/cases-candidate.tsv
      ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}
    ENVIRONMENT "HUNMIN_D3_HOST=ibus;HUNMIN_D3_CLIENT=candidate;${HUNMIN_D3_IBUS_SCHEMA_ENV};HUNMIN_D3_IBUS_ENGINE=$<TARGET_FILE:hunmin-ibus>;HUNMIN_D3_IBUS_COMPONENT=${CMAKE_CURRENT_BINARY_DIR}/frontends/ibus/hunmin.xml"
    LABELS tier-D3 slow SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
