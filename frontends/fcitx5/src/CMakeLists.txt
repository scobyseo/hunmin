find_package(Threads REQUIRED)
add_fcitx5_addon(hunmin_addon hunminadapter.cpp)
target_sources(hunmin_addon PRIVATE
    ${CMAKE_SOURCE_DIR}/frontends/common/session/hunmin_session.c
    ${CMAKE_SOURCE_DIR}/frontends/common/candidate/candidate_view.c
    ${CMAKE_SOURCE_DIR}/frontends/common/candidate/candidate_frontend.c
    ${CMAKE_SOURCE_DIR}/frontends/common/candidate/candidate_select_keys.c
    ${CMAKE_SOURCE_DIR}/frontends/common/config/hunmin_config.c)
target_include_directories(hunmin_addon PRIVATE
    ${CMAKE_SOURCE_DIR}/frontends/common/session
    ${CMAKE_SOURCE_DIR}/frontends/common/candidate
    ${CMAKE_SOURCE_DIR}/frontends/common/config)

# The editor-hint decision is the one core-owned pure contract:
# libhunmin/include/hunmin/editor_hint.h, reached via the hunmin target below.

# fcitx dlopens <Library>.so from the addon dir: file must be libhunmin.so
# (core libhunmin.so.0 is a DT_NEEDED, resolved by soname — same layout as
# fcitx5-hangul + system libhangul coexistence).
set_target_properties(hunmin_addon PROPERTIES
  OUTPUT_NAME hunmin
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fcitx5-addon")

target_link_libraries(hunmin_addon PRIVATE Fcitx5::Core Fcitx5::Config hunmin Threads::Threads)
if(UNIX)
  target_link_libraries(hunmin_addon PRIVATE m)
endif()
target_compile_definitions(hunmin_addon PRIVATE
  HUNMIN_DEFAULT_DATA_DIR="${CMAKE_INSTALL_FULL_DATADIR}/hunmin")

# Tier C trace mode (docs/trace-spec.md step 2, docs/TESTING.md). OFF by
# default: the code is #ifdef'd out, so a packaged addon carries no trace sink
# and no getenv on the key path. Enable with -DHUNMIN_TRACE=ON to make the
# SHIPPED library emit traces -- which matters because D1/D2/Tier C already
# dlopen this exact .so, so the traced binary is the shipped one.
option(HUNMIN_TRACE "Build the addon with the tier-C trace sink" OFF)
option(HUNMIN_SUGGESTION_RECORD "Build the FE25 candidate suggestion record" OFF)
if(HUNMIN_SUGGESTION_RECORD)
  target_sources(hunmin_addon PRIVATE
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion.c
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion_schema.c
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion_engine_sink.c
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion_model.c
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion_nf.c
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion_key.c
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion_ring.c
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion_crypto.c
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion/suggestion_hook.c
      ${CMAKE_CURRENT_SOURCE_DIR}/suggestion_timer.cpp)
  target_include_directories(hunmin_addon PRIVATE
      ${CMAKE_SOURCE_DIR}/frontends/common/suggestion
      ${CMAKE_SOURCE_DIR}/libhunmin/src
      ${CMAKE_SOURCE_DIR}/frontends/common/session)
  target_compile_definitions(hunmin_addon PRIVATE HUNMIN_SUGGESTION_RECORD=1 HUNMIN_SUGGESTION_ENGINE_SINK=1)
endif()
if(HUNMIN_TRACE)
  # The one C/C++ writer and the one session (issue #374): the bytes and the
  # values, shared with IBus and the TSF TIP. The writer carries a complete
  # explicit escaper instead of cJSON because the TSF TIP cannot link cJSON_*
  # from MSVC's hunmin.dll -- the split the old two-implementation arrangement
  # recorded.
  target_sources(hunmin_addon PRIVATE
      ${CMAKE_SOURCE_DIR}/frontends/common/trace/trace_session.c
      ${CMAKE_SOURCE_DIR}/frontends/common/trace/trace_dialect.c
      ${CMAKE_CURRENT_SOURCE_DIR}/trace/fcitx_trace.cpp)
  target_include_directories(hunmin_addon PRIVATE
      ${CMAKE_SOURCE_DIR}/frontends/common/trace)
  target_compile_definitions(hunmin_addon PRIVATE HUNMIN_TRACE)
endif()

install(TARGETS hunmin_addon DESTINATION "${CMAKE_INSTALL_LIBDIR}/fcitx5")

configure_file(hunmin.conf.in hunmin.conf @ONLY)
configure_file(hunmin-romaja.conf.in hunmin-romaja.conf @ONLY)
configure_file(hunmin-addon.conf.in.in hunmin-addon.conf @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/hunmin.conf"
              "${CMAKE_CURRENT_BINARY_DIR}/hunmin-romaja.conf"
        DESTINATION "${FCITX_INSTALL_PKGDATADIR}/inputmethod" COMPONENT config)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/hunmin-addon.conf" RENAME hunmin.conf
        DESTINATION "${FCITX_INSTALL_PKGDATADIR}/addon" COMPONENT config)
