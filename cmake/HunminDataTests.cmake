# Data and ABI contracts (tier-B). Rationale: docs/DESIGN-BUILD.md.
if(BUILD_TESTING AND Python3_FOUND)
  hunmin_add_test(NAME schema-contract COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/doctor.py ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data LABELS tier-B guard)
  hunmin_add_test(NAME data-split COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-data-split.py --build-dir ${CMAKE_CURRENT_BINARY_DIR} --cmake ${CMAKE_COMMAND} --sim $<TARGET_FILE:hunmin-sim> --config "$<CONFIG>" LABELS tier-B)
  hunmin_add_test(NAME krdict-fixture COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/krdict-fixture-check.py LABELS tier-B)
  # FE24 candidate fixture (#456): synthetic out-of-tree data, canonical token
  # goldens, doctor and the evaluation tool selfcheck; never restricted data.
  hunmin_add_test(NAME candidate-fixture-check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/candidate-fixture-check.py --lib $<TARGET_FILE:hunmin> LABELS tier-B)
  # #464 opt-in public held-out reproduction: instant SKIP (77) unless the
  # external public paths and documented expected files are supplied.
  hunmin_add_test(NAME candidate-public-reproduction COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/candidate-public-reproduction.py LABELS tier-B SKIP_RETURN_CODE 77)
  # App-read Android keypad symbol data (issue #297, KP11): a frontend data
  # contract, deliberately NOT part of doctor.py -- the engine never loads
  # this file, so its contract lives beside the other data contracts but
  # checks frontends/android/app/src/main/assets/keypad/symbols.json.
  hunmin_add_test(NAME keypad-symbol-data COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/symbol-data-check.py LABELS tier-B guard)
  hunmin_add_test(NAME host-guards COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/host-guard-check.py LABELS tier-B SKIP_RETURN_CODE 77)
  # KP25's stroke-cost evaluator: the classifier, on synthetic logs whose answers
  # are known by construction. Fast and device-free; the real sessions it scores
  # come from the trace sink (docs/INPUT-COST.md).
  # --sim: the package build runs out of tree (obj-x86_64-linux-gnu), so the
  # script's default build/hunmin-sim does not exist there; pass the target path
  # like the other sim-driven tests.
  hunmin_add_test(NAME input-cost-selfcheck COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/input-cost.py --selfcheck --sim $<TARGET_FILE:hunmin-sim> LABELS tier-B guard)
  # KP26's touch-geometry summariser: known distributions (centred, off-centre,
  # edge-heavy) plus the filters. Device-free; the points it scores come from the
  # `ui: touch` records (docs/TOUCH-GEOMETRY.md).
  hunmin_add_test(NAME touch-geometry-selfcheck COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/touch-geometry.py --selfcheck LABELS tier-B guard)
  # Issue #367: time attribution over a clocked session, deletion causes by
  # rule, and the geometry of presses with no engine answer. One clocked and
  # one unclocked synthetic session; device-free. It writes counts and line
  # numbers only (docs/USABILITY-0.4-PLAN.md §4).
  hunmin_add_test(NAME time-attribution-selfcheck COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/time-attribution.py --selfcheck LABELS tier-B guard)
endif()
if(BUILD_TESTING AND NOT WIN32)
  if(NOT HUNMIN_SUGGESTION_RECORD)
    hunmin_add_test(NAME abi COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/abi-check.sh $<TARGET_FILE:hunmin> ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/tests/abi/symbols.txt LABELS tier-B guard)
  endif()
  if(HUNMIN_SUGGESTION_RECORD)
    hunmin_add_test(NAME abi-suggestion COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/abi-check.sh $<TARGET_FILE:hunmin> ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/tests/abi/symbols-suggestion.txt LABELS tier-B guard)
  endif()
endif()
