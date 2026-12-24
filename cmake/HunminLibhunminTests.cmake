# libhunmin unit coverage. Rationale: docs/DESIGN-BUILD.md (1-line pointers here).
if(NOT BUILD_TESTING OR NOT Python3_FOUND)
  return()
endif()
add_executable(expr-test tools/expr_test.c)
target_include_directories(expr-test PRIVATE libhunmin/src)
target_sources(expr-test PRIVATE libhunmin/src/expr.c)
hunmin_add_test(NAME expr-vectors COMMAND expr-test LABELS tier-A)
add_executable(version-string-test libhunmin/tests/version-string-test.cpp)
target_link_libraries(version-string-test PRIVATE hunmin GTest::gtest_main)
target_link_options(version-string-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
# The expected value comes from the same CMake line the generated header does:
# a literal here would be a second home, and the two could drift like the
# "0.1.0" hunmin_version_string() did (issue #374).
target_compile_definitions(version-string-test PRIVATE HUNMIN_EXPECT_VERSION="${PROJECT_VERSION}")
hunmin_add_test(NAME version-string COMMAND version-string-test LABELS tier-A)

# Every home of the version, not only the C string: a bump in CMakeLists.txt
# alone leaves debian/changelog behind and this is red (docs/SPEC-RELEASE.md
# REL15). It reads the tree, not a build product, so it needs no data path.
hunmin_add_test(NAME version-strings-agree
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/version-strings-agree.py
                LABELS tier-A)

# The three spellings of meta.engine (sha, <sha>-dirty, unknown) are a contract,
# and the two easy-to-get-wrong ones are dirty and a tree with no .git
# (docs/trace-spec.md, issue #374).
hunmin_add_test(NAME build-id-spelling
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/build-id-check.py
                LABELS tier-G)

# One expected byte set for the one C/C++ trace writer (issue #374). The three
# frontends call the same functions; this asserts the bytes, not each caller.
add_executable(trace-dialect-vector libhunmin/tests/trace-dialect-vector.c
               frontends/common/trace/trace_dialect.c)
target_include_directories(trace-dialect-vector PRIVATE
                           libhunmin/include frontends/common/trace)
hunmin_add_test(NAME trace-dialect-vector
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/trace-dialect-vector.py
                        $<TARGET_FILE:trace-dialect-vector>
                LABELS tier-A)

# The reader half of the same promise (issue #374): one fixture per producer of
# the SAME session, one reader (tools/trace_schema.py), and the counts a person
# compares with what they typed must agree across all four. It also parses the C
# writer's field list, so a field added on one side alone fails here.
hunmin_add_test(NAME trace-fixtures
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/trace-fixtures-check.py
                LABELS tier-A)

add_executable(editor-hint-test libhunmin/tests/editor-hint-test.cpp)
target_link_libraries(editor-hint-test PRIVATE hunmin GTest::gtest_main)
target_link_options(editor-hint-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
hunmin_add_test(NAME engine-editor-hint-policy COMMAND editor-hint-test LABELS tier-A)
add_executable(candidate-tables-test libhunmin/tests/candidate-tables-test.cpp)
target_link_libraries(candidate-tables-test PRIVATE hunmin GTest::gtest_main)
target_link_options(candidate-tables-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
hunmin_add_test(NAME engine-candidates COMMAND candidate-tables-test LABELS tier-A WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
add_executable(commit-text-test libhunmin/tests/commit-text-test.cpp)
target_link_libraries(commit-text-test PRIVATE GTest::gtest_main)
target_link_options(commit-text-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
target_include_directories(commit-text-test PRIVATE libhunmin/include libhunmin/src ${HUNMIN_GENERATED_DIR} third_party/cJSON)
# Engine sources are compiled in here, so the dllimport defaults would contradict them (DESIGN-BUILD.md file layout).
target_compile_definitions(commit-text-test PRIVATE HUNMIN_STATIC)
target_sources(commit-text-test PRIVATE libhunmin/src/version.c libhunmin/src/tables.c libhunmin/src/schema_loader.c libhunmin/src/expr.c libhunmin/src/normalize.c libhunmin/src/ic.c libhunmin/src/buffered_preedit.c libhunmin/src/candidate.c libhunmin/src/candidate_tables.c libhunmin/src/wordset.c libhunmin/src/hangul_valid.c third_party/cJSON/cJSON.c)
hunmin_add_test(NAME engine-commit-text COMMAND commit-text-test LABELS tier-A WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
add_executable(process-key-test libhunmin/tests/process-key-test.cpp)
target_link_libraries(process-key-test PRIVATE hunmin GTest::gtest_main)
target_link_options(process-key-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
hunmin_add_test(NAME engine-process-key COMMAND process-key-test LABELS tier-A WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
add_executable(buffered-preedit-test libhunmin/tests/buffered-preedit-test.cpp)
target_link_libraries(buffered-preedit-test PRIVATE hunmin GTest::gtest_main)
target_link_options(buffered-preedit-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
hunmin_add_test(NAME engine-buffered-preedit COMMAND buffered-preedit-test LABELS tier-A WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
add_executable(wordset-test libhunmin/tests/wordset-test.cpp)
target_link_libraries(wordset-test PRIVATE hunmin GTest::gtest_main)
target_link_options(wordset-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
hunmin_add_test(NAME engine-wordset COMMAND wordset-test LABELS tier-A WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
add_executable(hangul-valid-test libhunmin/tests/hangul-valid-test.cpp)
target_link_libraries(hangul-valid-test PRIVATE hunmin GTest::gtest_main)
target_link_options(hangul-valid-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
hunmin_add_test(NAME engine-hangul-valid COMMAND hangul-valid-test LABELS tier-A WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
add_executable(candidate-model-test
    libhunmin/tests/candidate-model-test.cpp
    frontends/common/suggestion/suggestion.c
    frontends/common/suggestion/suggestion_schema.c
    frontends/common/suggestion/suggestion_nf.c
    frontends/common/suggestion/suggestion_key.c
    frontends/common/suggestion/suggestion_ring.c
    frontends/common/suggestion/suggestion_crypto.c
    frontends/common/session/hunmin_session.c
    frontends/common/candidate/candidate_select_keys.c
    third_party/cJSON/cJSON.c)
target_include_directories(candidate-model-test PRIVATE
    frontends/common/suggestion
    frontends/common/session
    frontends/common/candidate
    third_party/cJSON)
target_link_libraries(candidate-model-test PRIVATE hunmin GTest::gtest_main)
target_link_options(candidate-model-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
hunmin_add_test(NAME engine-candidate-model COMMAND candidate-model-test LABELS tier-A WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
add_executable(key-rule-test libhunmin/tests/key-rule-test.cpp)
target_link_libraries(key-rule-test PRIVATE hunmin GTest::gtest_main)
target_link_options(key-rule-test PRIVATE ${HUNMIN_TEST_LINK_OPTS})
target_include_directories(key-rule-test PRIVATE libhunmin/include)
hunmin_add_test(NAME engine-key-rule COMMAND key-rule-test LABELS tier-A WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} ENVIRONMENT "HUNMIN_DATA_PATH=${CMAKE_CURRENT_SOURCE_DIR}/libhunmin/data")
