# Candidate offer record and personal state (FE25 / #428). Rationale:
# docs/DESIGN-OFFER-RECORD.md §7. Label set follows docs/TESTING.md tiers:
# tier-A vector/ring, tier-C opt-out, tier-G reader/state selfchecks.
if(NOT BUILD_TESTING OR NOT Python3_FOUND)
  return()
endif()

set(HUNMIN_OFFER_COMMON_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer/offer_crypto.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer/offer_schema.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer/offer_nf.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer/offer_key.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer/offer_ring.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer/offer.c
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session/hunmin_session.c)

add_executable(offer-record-vector-test
    libhunmin/tests/offer-record-vector.c
    ${HUNMIN_OFFER_COMMON_SOURCES}
    third_party/cJSON/cJSON.c)
target_include_directories(offer-record-vector-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cJSON)
target_compile_definitions(offer-record-vector-test PRIVATE HUNMIN_OFFER_RECORD=1)
hunmin_add_test(NAME offer-record-vector
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/offer-record-vector-check.py
            $<TARGET_FILE:offer-record-vector-test>
    LABELS tier-A TIMEOUT 60)
set_tests_properties(offer-record-vector PROPERTIES COST 1.0)

add_executable(offer-ring-test
    libhunmin/tests/offer-ring-test.c
    ${HUNMIN_OFFER_COMMON_SOURCES})
target_include_directories(offer-ring-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src)
target_compile_definitions(offer-ring-test PRIVATE HUNMIN_OFFER_RECORD=1)
hunmin_add_test(NAME offer-ring-test
    COMMAND $<TARGET_FILE:offer-ring-test>
    LABELS tier-A TIMEOUT 120)
set_tests_properties(offer-ring-test PROPERTIES COST 1.0)

add_executable(offer-state-test
    libhunmin/tests/offer-state-test.c
    libhunmin/src/offer_state.c
    frontends/common/offer/offer_crypto.c)
target_include_directories(offer-state-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src)
target_compile_definitions(offer-state-test PRIVATE HUNMIN_OFFER_RECORD=1)
hunmin_add_test(NAME offer-state-selfcheck
    COMMAND $<TARGET_FILE:offer-state-test>
    LABELS tier-G TIMEOUT 120)
set_tests_properties(offer-state-selfcheck PROPERTIES COST 1.0)

hunmin_add_test(NAME offer-record-selfcheck
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/offer-record.py --selfcheck
    LABELS tier-G TIMEOUT 60)
set_tests_properties(offer-record-selfcheck PROPERTIES COST 1.0)

# The marker scan is the DEFAULT-build contract (design §2/§7): a flagged
# HUNMIN_OFFER_RECORD=ON build deliberately contains the markers, and its
# opt-out is verified by the runtime switch-off behaviour in offer-hook-test
# and offer-ring-test. The ABI guard checks the ON build exports no
# offer_state_* internal symbols as hunmin_*.
if(NOT HUNMIN_OFFER_RECORD)
  hunmin_add_test(NAME offer-optout
      COMMAND ${Python3_EXECUTABLE}
              ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-offer-optout.py
              --build-dir ${CMAKE_CURRENT_BINARY_DIR}
      LABELS tier-C TIMEOUT 60)
  set_tests_properties(offer-optout PROPERTIES COST 1.0)
  hunmin_add_test(NAME offer-optout-android
      COMMAND ${Python3_EXECUTABLE}
              ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-offer-optout.py
              --android-classes
              ${CMAKE_CURRENT_SOURCE_DIR}/frontends/android/app/build/tmp/kotlin-classes/debug
              --android-classes
              ${CMAKE_CURRENT_SOURCE_DIR}/frontends/android/app/build/tmp/kotlin-classes/release
              --android-apk-dir
              ${CMAKE_CURRENT_SOURCE_DIR}/frontends/android/app/build/outputs/apk/release
      LABELS tier-C TIMEOUT 60 SKIP_RETURN_CODE 77)
  set_tests_properties(offer-optout-android PROPERTIES COST 1.0)
endif()

add_executable(offer-hook-test
    libhunmin/tests/offer-hook-test.c
    ${HUNMIN_OFFER_COMMON_SOURCES}
    frontends/common/offer/offer_hook.c)
target_include_directories(offer-hook-test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer
    ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src)
target_compile_definitions(offer-hook-test PRIVATE HUNMIN_OFFER_RECORD=1)
hunmin_add_test(NAME offer-hook-test
    COMMAND $<TARGET_FILE:offer-hook-test>
    LABELS tier-A TIMEOUT 60)
set_tests_properties(offer-hook-test PROPERTIES COST 1.0)
if(HUNMIN_OFFER_RECORD)
  add_executable(offer-ingest-test
      libhunmin/tests/offer-ingest-test.c
      frontends/common/offer/offer_engine_sink.c
      frontends/common/offer/offer_crypto.c
      frontends/common/session/hunmin_session.c)
  target_include_directories(offer-ingest-test PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/offer
      ${CMAKE_CURRENT_SOURCE_DIR}/frontends/common/session
      ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/include
      ${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/src)
  target_compile_definitions(offer-ingest-test PRIVATE HUNMIN_OFFER_RECORD=1)
  target_link_libraries(offer-ingest-test PRIVATE hunmin)
  hunmin_add_test(NAME offer-ingest-test
      COMMAND $<TARGET_FILE:offer-ingest-test>
      LABELS tier-A TIMEOUT 60
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(offer-ingest-test PROPERTIES COST 1.0)
endif()
