# Cross-platform conformance (tier-C). Rationale: docs/DESIGN-BUILD.md.
if(NOT BUILD_TESTING)
  return()
endif()
hunmin_add_test(NAME conformance-coverage COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/conformance-coverage.py --check LABELS tier-C guard)
# The write path's own guard (issue #306): --emit must refuse a changed .gold
# without --accept-changed. Self-contained -- stub runner, no frontend needed.
hunmin_add_test(NAME trace-emit-guard COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/trace-emit-guard-test.py LABELS tier-C guard)
if(TARGET trace-emit)
  file(GLOB HUNMIN_CONFORMANCE_TRACES "${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/x11/*.trace.in")
  set(HUNMIN_CONFORMANCE_SAFE "")
  foreach(t IN LISTS HUNMIN_CONFORMANCE_TRACES)
    string(REPLACE ";" "\\;" t_esc "${t}")
    list(APPEND HUNMIN_CONFORMANCE_SAFE "${t_esc}")
  endforeach()
  foreach(t IN LISTS HUNMIN_CONFORMANCE_SAFE)
    string(REPLACE "\\;" ";" t_real "${t}")
    file(RELATIVE_PATH rel "${CMAKE_CURRENT_SOURCE_DIR}" "${t_real}")
    string(REGEX REPLACE "[^A-Za-z0-9._-]" "_" name "${rel}")
    # --sim: a word-buffered case's delivery points are the shared layer's own
    # answers (hunmin-sim --layer word), not something derivable from tier A --
    # docs/OPTIONS-MEASURED.md §PLT-8. Passing the built simulator makes the
    # check independent of where a developer's build directory happens to be.
    hunmin_add_test(NAME conformance-${name} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/trace-check.py "${t_real}" --runner $<TARGET_FILE:trace-emit> --sim $<TARGET_FILE:hunmin-sim> LABELS tier-C SKIP_RETURN_CODE 77 TIMEOUT 120)
  endforeach()
else()
  message(STATUS "Tier C: skipped (build with -DHUNMIN_TRACE_BUILD=ON)")
endif()
# The IBus frontend replays the SAME x11 corpus through its own translation and
# key path (issue #316). The .gold files are shared with the fcitx5 lane: one
# expectation, two frontends (FE10). Where the two legitimately differ it is a
# finding to record beside the assertion, not a second corpus.
if(TARGET ibus-trace-emit)
  file(GLOB HUNMIN_IBUS_CONFORMANCE_TRACES "${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/x11/*.trace.in")
  foreach(t IN LISTS HUNMIN_IBUS_CONFORMANCE_TRACES)
    file(RELATIVE_PATH rel "${CMAKE_CURRENT_SOURCE_DIR}" "${t}")
    string(REGEX REPLACE "[^A-Za-z0-9._-]" "_" name "${rel}")
    hunmin_add_test(NAME conformance-ibus-${name} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/trace-check.py "${t}" --runner $<TARGET_FILE:ibus-trace-emit> --sim $<TARGET_FILE:hunmin-sim> LABELS tier-C SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
  endforeach()
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/android-trace-emit.sh")
  file(GLOB HUNMIN_ANDROID_CONFORMANCE_TRACES "${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/android/*.trace.in")
  if(HUNMIN_ANDROID_CONFORMANCE_TRACES)
    set(HUNMIN_ANDROID_CONFORMANCE_SAFE "")
    foreach(t IN LISTS HUNMIN_ANDROID_CONFORMANCE_TRACES)
      string(REPLACE ";" "\\;" t_esc "${t}")
      list(APPEND HUNMIN_ANDROID_CONFORMANCE_SAFE "${t_esc}")
    endforeach()
    foreach(t IN LISTS HUNMIN_ANDROID_CONFORMANCE_SAFE)
      string(REPLACE "\\;" ";" t_real "${t}")
      file(RELATIVE_PATH rel "${CMAKE_CURRENT_SOURCE_DIR}" "${t_real}")
      string(REGEX REPLACE "[^A-Za-z0-9._-]" "_" name "${rel}")
      hunmin_add_test(NAME engine-android-conformance-${name} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/trace-check.py "${t_real}" --runner ${CMAKE_CURRENT_SOURCE_DIR}/tools/android-trace-emit.sh LABELS tier-C SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "HUNMIN_BUILD_DIR=${CMAKE_BINARY_DIR}")
      list(APPEND HUNMIN_ANDROID_CONFORMANCE_TEST_NAMES engine-android-conformance-${name})
      # The first classpath materialisation is the largest single test cost
      # on a cold Gradle build cache; give the group enough priority that
      # builds-android (which DEPENDS on it) can start as soon as they finish.
      set_tests_properties(engine-android-conformance-${name} PROPERTIES COST 60.0)
    endforeach()
  else()
    message(STATUS "Tier C Android: no trace files found")
  endif()
else()
  message(STATUS "Tier C Android: skipped (tools/android-trace-emit.sh not found)")
endif()
if(NOT BUILD_TESTING OR NOT Python3_FOUND)
  return()
endif()
if(TARGET hunmin_addon AND NOT HUNMIN_TRACE)
  hunmin_add_test(NAME trace-optout COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-trace-optout.py $<TARGET_FILE:hunmin_addon> LABELS tier-C)
endif()
# The IBus engine carries the same opt-in sink; the shipped binary must be
# free of it too (TRACK-autoswitch-improvement-1's personal-key dialect is frontend-independent).
if(TARGET hunmin-ibus AND NOT HUNMIN_TRACE)
  hunmin_add_test(NAME trace-optout-ibus COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-trace-optout.py $<TARGET_FILE:hunmin-ibus> LABELS tier-C)
endif()
hunmin_add_test(NAME keymap-fixture COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/keymap-fixture.py LABELS tier-C SKIP_RETURN_CODE 77)
set_tests_properties(keymap-fixture PROPERTIES COST 2.4)
