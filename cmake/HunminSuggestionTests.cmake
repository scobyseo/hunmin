# Candidate suggestion record and personal state (FE25 / #428). Rationale:
# docs/DESIGN-SUGGESTION-RECORD.md §7. Label set follows docs/TESTING.md tiers:
# tier-A vector/ring, tier-C opt-out, tier-G reader/state selfchecks.
if(NOT BUILD_TESTING OR NOT Python3_FOUND)
  return()
endif()

set(HUNMIN_SUGGESTION_COMMON_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion/suggestion_crypto.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion/suggestion_schema.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion/suggestion_nf.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion/suggestion_key.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion/suggestion_ring.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion/suggestion.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion/suggestion_model.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session/hunmin_session.c)

add_executable(suggestion-record-vector-test
    libhunmin/tests/suggestion-record-vector.c
    ${HUNMIN_SUGGESTION_COMMON_SOURCES}
    third_party/cJSON/cJSON.c)
target_include_directories(suggestion-record-vector-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cJSON)
target_compile_definitions(suggestion-record-vector-test PRIVATE HUNMIN_SUGGESTION_RECORD=1)
hunmin_add_test(NAME suggestion-record-vector
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/suggestion-record-vector-check.py
            $<TARGET_FILE:suggestion-record-vector-test>
    LABELS tier-A TIMEOUT 60)
set_tests_properties(suggestion-record-vector PROPERTIES COST 1.0)

add_executable(suggestion-ring-test
    libhunmin/tests/suggestion-ring-test.c
    ${HUNMIN_SUGGESTION_COMMON_SOURCES})
target_include_directories(suggestion-ring-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src)
target_compile_definitions(suggestion-ring-test PRIVATE HUNMIN_SUGGESTION_RECORD=1)
hunmin_add_test(NAME suggestion-ring-test
    COMMAND $<TARGET_FILE:suggestion-ring-test>
    LABELS tier-A TIMEOUT 120)
set_tests_properties(suggestion-ring-test PROPERTIES COST 1.0)

add_executable(suggestion-state-test
    libhunmin/tests/suggestion-state-test.c
    libhunmin/src/suggestion_state.c
    frontends/common/suggestion/suggestion_crypto.c)
target_include_directories(suggestion-state-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src)
target_compile_definitions(suggestion-state-test PRIVATE HUNMIN_SUGGESTION_RECORD=1)
hunmin_add_test(NAME suggestion-state-selfcheck
    COMMAND $<TARGET_FILE:suggestion-state-test>
    LABELS tier-G TIMEOUT 120)
set_tests_properties(suggestion-state-selfcheck PROPERTIES COST 1.0)

hunmin_add_test(NAME suggestion-record-selfcheck
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/suggestion-record.py --selfcheck
    LABELS tier-G TIMEOUT 60)
set_tests_properties(suggestion-record-selfcheck PROPERTIES COST 1.0)

# The marker scan is the DEFAULT-build contract (design §2/§7): a flagged
# HUNMIN_SUGGESTION_RECORD=ON build deliberately contains the markers, and its
# opt-out is verified by the runtime switch-off behaviour in suggestion-hook-test
# and suggestion-ring-test. The ABI guard checks the ON build exports no
# suggestion_state_* internal symbols as hunmin_*.
if(NOT HUNMIN_SUGGESTION_RECORD)
  hunmin_add_test(NAME suggestion-optout
      COMMAND ${Python3_EXECUTABLE}
              ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-suggestion-optout.py
              --build-dir ${CMAKE_CURRENT_BINARY_DIR}
      LABELS tier-C TIMEOUT 60)
  set_tests_properties(suggestion-optout PROPERTIES COST 1.0)
  hunmin_add_test(NAME suggestion-optout-android
      COMMAND ${Python3_EXECUTABLE}
              ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-suggestion-optout.py
              --android-classes
              ${CMAKE_CURRENT_SOURCE_DIR}/frontends/android/app/build/tmp/kotlin-classes/debug
              --android-classes
              ${CMAKE_CURRENT_SOURCE_DIR}/frontends/android/app/build/tmp/kotlin-classes/release
              --android-apk-dir
              ${CMAKE_CURRENT_SOURCE_DIR}/frontends/android/app/build/outputs/apk/release
              --android-apk-dir
              ${CMAKE_CURRENT_SOURCE_DIR}/frontends/android/app/build/outputs/apk/debug
      LABELS tier-C TIMEOUT 60 SKIP_RETURN_CODE 77)
  set_tests_properties(suggestion-optout-android PROPERTIES COST 1.0)
endif()

add_executable(suggestion-hook-test
    libhunmin/tests/suggestion-hook-test.c
    ${HUNMIN_SUGGESTION_COMMON_SOURCES}
    frontends/common/suggestion/suggestion_hook.c)
target_include_directories(suggestion-hook-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src)
target_compile_definitions(suggestion-hook-test PRIVATE HUNMIN_SUGGESTION_RECORD=1)
if(HUNMIN_SUGGESTION_RECORD)
  target_sources(suggestion-hook-test PRIVATE
      frontends/common/suggestion/suggestion_engine_sink.c
      frontends/common/suggestion/suggestion_crypto.c
      frontends/common/candidate/candidate_view.c
      frontends/common/candidate/candidate_frontend.c
      frontends/common/candidate/candidate_select_keys.c
      frontends/common/config/hunmin_config.c)
  target_include_directories(suggestion-hook-test PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/candidate
      ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/config)
  target_link_libraries(suggestion-hook-test PRIVATE hunmin)
  if(UNIX)
    target_link_libraries(suggestion-hook-test PRIVATE m)
  endif()
  target_compile_definitions(suggestion-hook-test PRIVATE HUNMIN_SUGGESTION_ENGINE_TEST=1 HUNMIN_SUGGESTION_ENGINE_SINK=1)
endif()
hunmin_add_test(NAME suggestion-hook-test
    COMMAND $<TARGET_FILE:suggestion-hook-test>
    LABELS tier-A TIMEOUT 60
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(suggestion-hook-test PROPERTIES COST 1.0)
# Shared Linux candidate frontend glue test (FE24/FE25 #462): no frontend
# host; the writer is compiled unconditionally into the test binary.
add_executable(candidate-frontend-test
    libhunmin/tests/candidate-frontend-test.c
    ${HUNMIN_SUGGESTION_COMMON_SOURCES}
    frontends/common/suggestion/suggestion_hook.c
    frontends/common/candidate/candidate_view.c
    frontends/common/candidate/candidate_frontend.c
    frontends/common/candidate/candidate_select_keys.c
    frontends/common/config/hunmin_config.c
    third_party/cJSON/cJSON.c)
target_include_directories(candidate-frontend-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/candidate
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/config
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cJSON)
target_compile_definitions(candidate-frontend-test PRIVATE HUNMIN_SUGGESTION_RECORD=1)
target_link_libraries(candidate-frontend-test PRIVATE hunmin)
if(UNIX)
    target_link_libraries(candidate-frontend-test PRIVATE m)
endif()
hunmin_add_test(NAME candidate-frontend
    COMMAND $<TARGET_FILE:candidate-frontend-test>
    LABELS tier-A TIMEOUT 60
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(candidate-frontend PROPERTIES COST 1.0)

if(HUNMIN_SUGGESTION_RECORD)
  add_executable(suggestion-ingest-test
      libhunmin/tests/suggestion-ingest-test.c
      frontends/common/suggestion/suggestion_engine_sink.c
      frontends/common/suggestion/suggestion_model.c
      frontends/common/suggestion/suggestion_crypto.c
      frontends/common/suggestion/suggestion_key.c
      frontends/common/suggestion/suggestion_ring.c
      frontends/common/suggestion/suggestion_schema.c
      frontends/common/suggestion/suggestion_nf.c
      frontends/common/suggestion/suggestion.c
      frontends/common/session/hunmin_session.c)
  target_include_directories(suggestion-ingest-test PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/suggestion
      ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
      ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
      ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src)
  target_compile_definitions(suggestion-ingest-test PRIVATE HUNMIN_SUGGESTION_RECORD=1)
  target_link_libraries(suggestion-ingest-test PRIVATE hunmin)
  hunmin_add_test(NAME suggestion-ingest-test
      COMMAND $<TARGET_FILE:suggestion-ingest-test>
      LABELS tier-A TIMEOUT 60
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(suggestion-ingest-test PROPERTIES COST 1.0)
endif()
