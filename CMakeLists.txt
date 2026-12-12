cmake_minimum_required(VERSION 3.24)
project(DarkReign LANGUAGES C CXX)

option(DARKREIGN_PORTMASTER "Build Linux/PortMaster native target" OFF)

if(CMAKE_SIZEOF_VOID_P LESS 8)
    message(FATAL_ERROR "A native 64-bit toolchain is required.")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32)
if(NOT MSVC)
    message(FATAL_ERROR "The Windows build requires MSVC.")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# Build SDL3 as a static library BEFORE applying project-wide /W4 /WX flags so
# third-party C sources compile cleanly with the same static MSVC CRT (/MT).
set(SDL3_SOURCE "${CMAKE_SOURCE_DIR}/artifacts/dependencies/SDL3")
if(NOT EXISTS "${SDL3_SOURCE}/CMakeLists.txt")
    message(FATAL_ERROR "Run python tools/project.py build (or setup) to acquire pinned SDL3 sources.")
endif()
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_UNINSTALL OFF CACHE BOOL "" FORCE)
set(SDL_AUDIO ON CACHE BOOL "" FORCE)
set(SDL_JOYSTICK OFF CACHE BOOL "" FORCE)
set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
set(SDL_POWER OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_OPENGL ON CACHE BOOL "" FORCE)
set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
set(SDL_VULKAN OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
# DirectX off: no D3D renderers and no DXGI factory at video init, so the
# SDL2-era D3D loader patch is not needed with SDL3.
set(SDL_DIRECTX OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
add_subdirectory("${SDL3_SOURCE}" "${CMAKE_BINARY_DIR}/sdl3" EXCLUDE_FROM_ALL)

set(SDL3_MIXER_SOURCE "${CMAKE_SOURCE_DIR}/artifacts/dependencies/SDL3_mixer")
if(NOT EXISTS "${SDL3_MIXER_SOURCE}/CMakeLists.txt")
    message(FATAL_ERROR "Run python tools/project.py build to acquire pinned SDL3_mixer sources.")
endif()
set(BUILD_SHARED_LIBS OFF)
set(SDLMIXER_VENDORED OFF CACHE BOOL "" FORCE)
set(SDLMIXER_DEPS_SHARED OFF CACHE BOOL "" FORCE)
foreach(codec AIFF VOC AU FLAC GME MOD MP3 MIDI OPUS WAVPACK VORBIS_VORBISFILE VORBIS_TREMOR)
    set(SDLMIXER_${codec} OFF CACHE BOOL "" FORCE)
endforeach()
set(SDLMIXER_VORBIS_STB ON CACHE BOOL "" FORCE)
set(SDLMIXER_WAVE ON CACHE BOOL "" FORCE)
set(SDLMIXER_INSTALL OFF CACHE BOOL "" FORCE)
set(SDLMIXER_TESTS OFF CACHE BOOL "" FORCE)
set(SDLMIXER_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${SDL3_MIXER_SOURCE}" "${CMAKE_BINARY_DIR}/sdl3_mixer" EXCLUDE_FROM_ALL)

elseif(UNIX)
    if(DARKREIGN_PORTMASTER)
        set(CMAKE_SKIP_RPATH ON)
    else()
        find_package(OpenGL REQUIRED)
    endif()

    # The engine sources use SDL3. The device probes under ports/portmaster are
    # still SDL2-era and are not built by this configuration.
    set(DARKREIGN_SDL3_INCLUDE "" CACHE PATH "Target SDL3 header directory")
    set(DARKREIGN_SDL3_LIBRARY "" CACHE FILEPATH "Target SDL3 shared library")
    set(DARKREIGN_SDL3_MIXER_INCLUDE "" CACHE PATH "Target SDL3_mixer header directory")
    set(DARKREIGN_SDL3_MIXER_LIBRARY "" CACHE FILEPATH "Target SDL3_mixer shared library")
    if(DARKREIGN_SDL3_INCLUDE AND DARKREIGN_SDL3_LIBRARY)
        add_library(darkreign-sdl3 SHARED IMPORTED)
        set_target_properties(darkreign-sdl3 PROPERTIES
            IMPORTED_LOCATION "${DARKREIGN_SDL3_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${DARKREIGN_SDL3_INCLUDE}")
        set(portmaster_sdl darkreign-sdl3)
    elseif(CMAKE_CROSSCOMPILING OR DARKREIGN_SDL3_INCLUDE OR DARKREIGN_SDL3_LIBRARY)
        message(FATAL_ERROR "Provide both DARKREIGN_SDL3_INCLUDE and DARKREIGN_SDL3_LIBRARY.")
    else()
        find_package(SDL3 REQUIRED CONFIG)
        set(portmaster_sdl SDL3::SDL3)
    endif()
    if(DARKREIGN_SDL3_MIXER_INCLUDE AND DARKREIGN_SDL3_MIXER_LIBRARY)
        add_library(darkreign-sdl3-mixer SHARED IMPORTED)
        set_target_properties(darkreign-sdl3-mixer PROPERTIES
            IMPORTED_LOCATION "${DARKREIGN_SDL3_MIXER_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${DARKREIGN_SDL3_MIXER_INCLUDE}")
        set(portmaster_sdl_mixer darkreign-sdl3-mixer)
    elseif(CMAKE_CROSSCOMPILING OR DARKREIGN_SDL3_MIXER_INCLUDE OR DARKREIGN_SDL3_MIXER_LIBRARY)
        message(FATAL_ERROR "Provide both DARKREIGN_SDL3_MIXER_INCLUDE and DARKREIGN_SDL3_MIXER_LIBRARY.")
    else()
        find_package(SDL3_mixer REQUIRED CONFIG)
        set(portmaster_sdl_mixer SDL3_mixer::SDL3_mixer)
    endif()
else()
    message(FATAL_ERROR "Use MSVC on Windows or build on Linux.")
endif()

set(LIBSMACKER_SOURCE "${CMAKE_SOURCE_DIR}/artifacts/dependencies/libsmacker")
if(NOT EXISTS "${LIBSMACKER_SOURCE}/smacker.c")
    message(FATAL_ERROR "Run python tools/project.py build to acquire and patch pinned libsmacker sources.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${LIBSMACKER_SOURCE}/smacker.c")
file(SHA256 "${LIBSMACKER_SOURCE}/smacker.c" LIBSMACKER_SHA256)
if(NOT LIBSMACKER_SHA256 STREQUAL "59c902282317f6e62bc76ab5fb24471c8509937584f0123fd55ecb5d991bb182")
    message(FATAL_ERROR "Run python tools/project.py build to patch pinned libsmacker sources.")
endif()
if(WIN32 OR NOT DARKREIGN_PORTMASTER)
    add_library(darkreign-libsmacker STATIC "${LIBSMACKER_SOURCE}/smacker.c")
else()
    add_library(darkreign-libsmacker SHARED "${LIBSMACKER_SOURCE}/smacker.c")
    set_target_properties(darkreign-libsmacker PROPERTIES OUTPUT_NAME smacker NO_SONAME OFF SOVERSION 1)
endif()
if(UNIX)
    target_compile_options(darkreign-libsmacker PUBLIC -fsigned-char)
endif()
target_include_directories(darkreign-libsmacker SYSTEM PUBLIC "${LIBSMACKER_SOURCE}")
if(WIN32)
    target_compile_definitions(darkreign-libsmacker PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

set(ANET_SOURCE "${CMAKE_SOURCE_DIR}/artifacts/dependencies/anet")
set(ANET_HEADER "${ANET_SOURCE}/h/anet.h")
if(NOT EXISTS "${ANET_HEADER}")
    message(FATAL_ERROR "Run python tools/project.py build to acquire pinned ANet sources.")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ANET_HEADER}")
file(STRINGS "${ANET_HEADER}" ANET_PATCH_MARKER
    REGEX "DarkReignRE: win64 static anet2 [+] Linux LP64 nonblocking UDP; portmaster-mp v1" LIMIT_COUNT 1)
if(NOT ANET_PATCH_MARKER)
    message(FATAL_ERROR "Run python tools/project.py build to patch pinned ANet sources.")
endif()
set(anet_includes h demo/utils src/tca src/3rdparty/d3des src/3rdparty/md5 src/score)
if(WIN32)
    list(APPEND anet_includes src/win/h src/win/stub)
    set(anet_driver_sources "${ANET_SOURCE}/src/win/winets/wstcp.c"
        "${ANET_SOURCE}/src/win/winets/wstcpdll.c")
    set(anet_lan_sources "${ANET_SOURCE}/src/win/winets/adialup.c")
    set(anet_platform_sources src/win/dp/enumapp.c src/win/dp/launchap.c)
    set(anet_type STATIC)
else()
    set(anet_driver_sources "${ANET_SOURCE}/src/linux/uudp/uudps.c")
    set(anet_platform_sources src/linux/dp/enumapp.c src/linux/dp/launchap.c)
    if(DARKREIGN_PORTMASTER)
        set(anet_type SHARED)
    else()
        set(anet_type STATIC)
    endif()
endif()
list(TRANSFORM anet_includes PREPEND "${ANET_SOURCE}/")
add_library(darkreign-anet-winets2 OBJECT ${anet_driver_sources})
target_compile_definitions(darkreign-anet-winets2 PRIVATE ANET_DRIVER_PREFIX=winets2_)
add_library(darkreign-anet-wudplan OBJECT ${anet_driver_sources} ${anet_lan_sources})
target_compile_definitions(darkreign-anet-wudplan PRIVATE ANET_DRIVER_PREFIX=wudplan_ TCP_LAN)

set(anet_sources
    src/dp/q.c src/dp/dpio.c src/dp/dprint.c src/dp/dynatab.c src/dp/ini.c src/dp/assoctab.c
    src/dp/delay.c src/dp/dp2.c src/dp/dptab.c src/dp/hkeytab.c src/dp/enumsrv2.c src/dp/dpprivy.c
    src/dp/dpexcept.c src/dp/dpscore.c src/dp/deltas.c src/dp/ptimer.c src/dp/dpuser.c
    src/dp/dpshutdn.c src/dp/launchparams.c src/dp/dictset.c
    src/tca/tca.c src/tca/tcapw.c src/tca/tserv.c src/tca/tserva.c src/tca/crypttab.c
    src/score/scorerep.c src/3rdparty/d3des/d3des.c src/3rdparty/md5/md5c.c
    demo/utils/mywcs.c demo/utils/eclock.c demo/utils/dpcrc32.c demo/utils/logpkt.c
    ${anet_platform_sources})
list(TRANSFORM anet_sources PREPEND "${ANET_SOURCE}/")
add_library(darkreign-anet ${anet_type} ${anet_sources} src/re/anet_static_drivers.c
    $<TARGET_OBJECTS:darkreign-anet-winets2> $<TARGET_OBJECTS:darkreign-anet-wudplan>)
foreach(target darkreign-anet darkreign-anet-winets2 darkreign-anet-wudplan)
    target_include_directories(${target} SYSTEM PRIVATE ${anet_includes})
    target_compile_definitions(${target} PRIVATE ANET_NO_AEH COMM_INST dp_ANET2 DYNALINK=1)
    if(WIN32)
        target_compile_definitions(${target} PRIVATE ANET_STATIC WIN32 _WINDOWS
            NO_DLLMAIN WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
        target_compile_options(${target} PRIVATE /W2)
    else()
        target_compile_definitions(${target} PRIVATE UNIX LINUX _GNU_SOURCE ANET_PREFIXED_UDP
            stricmp=strcasecmp strnicmp=strncasecmp)
        target_compile_options(${target} PRIVATE -fsigned-char -fPIC)
    endif()
endforeach()
target_include_directories(darkreign-anet SYSTEM INTERFACE "${ANET_SOURCE}/h")
if(WIN32)
target_link_libraries(darkreign-anet PUBLIC ws2_32 winmm)
elseif(DARKREIGN_PORTMASTER)
    set_target_properties(darkreign-anet PROPERTIES OUTPUT_NAME anet NO_SONAME OFF SOVERSION 1
        SKIP_BUILD_RPATH ON)
    target_link_options(darkreign-anet PRIVATE -Wl,--no-undefined)
endif()

add_executable(anet_lan_probe EXCLUDE_FROM_ALL
    ports/portmaster/tests/anet_lan_probe.cpp src/re/dk_imports.cpp)
target_include_directories(anet_lan_probe PRIVATE src/re)
target_link_libraries(anet_lan_probe PRIVATE darkreign-anet)
if(WIN32)
    target_compile_definitions(anet_lan_probe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

if(WIN32)
# Sources are UTF-8. Without /utf-8, MSVC reads them in the system code page and
# non-English Windows (e.g. Korean CP949) fails with C4819 under /WX.
add_compile_options(/utf-8 /W4 /WX /Z7 $<$<COMPILE_LANGUAGE:CXX>:/EHsc>)
if(CMAKE_GENERATOR MATCHES "Visual Studio")
    # Compile multiple translation units in parallel within each MSBuild project.
    add_compile_options(/MP)
endif()

# --- Core dependencies ---

find_package(OpenGL REQUIRED)

if(NOT EXISTS "${CMAKE_SOURCE_DIR}/src/re/dk_data.cpp")
    message(FATAL_ERROR "Missing generated src/re/dk_data.cpp. Run: py -3 -B tools/research/extract_dk_data.py --input \"<Dark Reign install>\\dkreign.exe\" (or py -3 -B tools/project.py setup --install \"<Dark Reign install>\").")
endif()
set(darkreign_data_sources src/re/dk_data.cpp)
else()
    add_compile_options(-Wall -Wextra -Werror -Wno-unknown-pragmas)
    set(darkreign_platform_sources src/re/dk_platform_posix.cpp)
    if(DARKREIGN_PORTMASTER)
        list(APPEND darkreign_platform_sources src/re/handheld_input.cpp)
    endif()
    set(darkreign_data_sources src/re/dk_data_runtime.cpp src/re/dk_pe32_loader.cpp)
endif()

set(DARKREIGN_NATIVE_SOURCES
    dk_platform.cpp random.cpp crc32.cpp id.cpp geom.cpp sortlist.cpp priqueue.cpp linklist.cpp
    genllist.cpp nrutil.cpp line.cpp ll.cpp slist.cpp expressn.cpp timer.cpp cfile.cpp pack.cpp
    str.cpp mlstring.cpp packman.cpp utils.cpp textfile.cpp tftact.cpp tfparse.cpp parse_it.cpp
    path.cpp pathsrch.cpp pathsrch_astar.cpp pathsrch_move.cpp pathsrch_process.cpp
    pathsrch_queue.cpp pathsrch_trace.cpp pathsrch_unit.cpp map.cpp mapgrid.cpp terrain.cpp
    tile.cpp seemap.cpp stratmap.cpp fog.cpp grassfire.cpp cre.cpp blobs.cpp effects.cpp
    syncstr.cpp region.cpp pixmap.cpp pcx.cpp backbuf.cpp display.cpp bmp.cpp palstuff.cpp
    video.cpp video_blit.cpp video_gl.cpp graph.cpp graph_blit.cpp blend.cpp sprite.cpp anim.cpp cursor.cpp
    font.cpp sortdisp.cpp ovl.cpp sound.cpp audio_backend.cpp gamemsg.cpp codemsg.cpp mouse.cpp input.cpp
    dierrno.cpp dderrno.cpp key.cpp sdl_input.cpp event.cpp schedule.cpp team.cpp mp_teams.cpp squad.cpp
    damage.cpp weapon.cpp target.cpp expl.cpp hlthexpl.cpp swave.cpp vortex.cpp blip.cpp
    trail.cpp phaseeff.cpp plasma.cpp unitid.cpp partid.cpp buildid.cpp unitlist.cpp
    iterate.cpp unitinit.cpp parts.cpp unitproc.cpp unitmisc.cpp unitmove.cpp unitact.cpp
    prereq.cpp ap.cpp orders.cpp build.cpp endcond.cpp tfgen.cpp tfunit.cpp tfbuild.cpp
    tfweapon.cpp tfovl.cpp tfscen.cpp tfendcnd.cpp ai.cpp aip.cpp ai_match.cpp ai_parts.cpp
    ai_debug.cpp ai_team.cpp aibuild.cpp save.cpp save_archive.cpp saveblk.cpp saveptr.cpp saveget.cpp
    igiinit.cpp igizone.cpp igidisp.cpp igievnt.cpp briefing.cpp edit.cpp shell_chunks.cpp
    shell_cdrom.cpp shell_redsmk.cpp movie_backend.cpp shell_redwin.cpp shell.cpp tactics.cpp debug.cpp error.cpp
    tlog.cpp deb_cons.cpp getargs.cpp adv_settings.cpp adv_attackmove.cpp adv_help.cpp adv_mp4.cpp adv_rally.cpp adv_sidecar.cpp)
list(TRANSFORM DARKREIGN_NATIVE_SOURCES PREPEND "src/re/")
if(WIN32)
set_source_files_properties(src/re/expressn.cpp src/re/parse_it.cpp src/re/pathsrch.cpp src/re/pathsrch_astar.cpp src/re/sortlist.cpp src/re/terrain.cpp src/re/palstuff.cpp src/re/schedule.cpp
    PROPERTIES COMPILE_OPTIONS "/fp:strict")
set_source_files_properties(src/re/swave.cpp src/re/vortex.cpp src/re/phaseeff.cpp src/re/plasma.cpp
    PROPERTIES COMPILE_OPTIONS "/fp:fast;/Oi")
set_source_files_properties(src/re/unitproc.cpp src/re/unitmove.cpp src/re/unitact.cpp
    PROPERTIES COMPILE_OPTIONS "/fp:strict")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(UNIX)
    set(darkreign_runtime_include "${CMAKE_CURRENT_BINARY_DIR}/runtime-data")
    set(darkreign_runtime_generator "${CMAKE_CURRENT_SOURCE_DIR}/ports/portmaster/cmake/generate_runtime_data.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${darkreign_runtime_generator}" tools/research/extract_dk_data.py src/re/dk_data.h)
    execute_process(COMMAND "${Python3_EXECUTABLE}" -B "${darkreign_runtime_generator}"
        "${darkreign_runtime_include}" COMMAND_ERROR_IS_FATAL ANY)
endif()
set(ZLIB_104_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/re/third_party/zlib-1.0.4")
set(ZLIB_104_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/zlib104")
set(zlib_sources adler32.c compress.c deflate.c infblock.c infcodes.c inffast.c
    inflate.c inftrees.c infutil.c trees.c uncompr.c zutil.c)
set(zlib_inputs ${zlib_sources} infutil.h)
set(zlib_outputs ${zlib_sources} infutil.h)
list(TRANSFORM zlib_inputs PREPEND "${ZLIB_104_DIR}/")
list(TRANSFORM zlib_outputs PREPEND "${ZLIB_104_BUILD_DIR}/")
list(TRANSFORM zlib_sources PREPEND "${ZLIB_104_BUILD_DIR}/")
set(prepare_zlib "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_zlib104.py")
add_custom_command(OUTPUT ${zlib_outputs}
    COMMAND "${Python3_EXECUTABLE}" -B "${prepare_zlib}" "${ZLIB_104_DIR}" "${ZLIB_104_BUILD_DIR}"
    DEPENDS "${prepare_zlib}" ${zlib_inputs}
    COMMENT "Preparing zlib 1.0.4 build sources"
    VERBATIM)
add_library(darkreign-zlib104 STATIC ${zlib_sources})
target_include_directories(darkreign-zlib104 PRIVATE "${ZLIB_104_DIR}")
target_compile_definitions(darkreign-zlib104 PRIVATE Z_PREFIX)
if(UNIX AND NOT DARKREIGN_PORTMASTER)
    target_compile_options(darkreign-zlib104 PRIVATE
        -Wno-error=implicit-fallthrough -Wno-error=sign-compare)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set_source_files_properties(src/re/deb_cons.cpp src/re/mm_asvr.cpp src/re/mm_instant_entry.cpp src/re/net_session.cpp
            PROPERTIES COMPILE_OPTIONS -Wno-error=stringop-truncation)
        set_source_files_properties(src/re/tlog.cpp PROPERTIES COMPILE_OPTIONS -Wno-error=format-truncation)
        set_source_files_properties(src/re/movie_backend.cpp src/re/save.cpp
            PROPERTIES COMPILE_OPTIONS -Wno-error=ignored-attributes)
    endif()
endif()

add_library(darkreign-engine OBJECT
    ${DARKREIGN_NATIVE_SOURCES} ${darkreign_platform_sources} ${darkreign_data_sources} src/re/dk_imports.cpp
    src/re/me_font.cpp
    src/re/activlink_list.cpp src/re/net.cpp src/re/net_round.cpp src/re/net_server.cpp
    src/re/net_session.cpp src/re/net_slot.cpp src/re/net_trans.cpp src/re/net_update.cpp
    src/re/net_zlib.cpp)
target_include_directories(darkreign-engine PUBLIC src/re)
if(WIN32)
# Keep the legacy CRT copy/format contracts in the two pinned protocol translations.
set_source_files_properties(src/re/net_session.cpp src/re/net_trans.cpp
    PROPERTIES COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
target_compile_definitions(darkreign-engine PUBLIC
    SDL_MAIN_HANDLED UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(darkreign-engine PUBLIC
    darkreign-zlib104 SDL3::SDL3-static SDL3_mixer::SDL3_mixer-static darkreign-libsmacker OpenGL::GL
    darkreign-anet ws2_32 winmm user32 gdi32 shell32 dbghelp ole32 mfplat mfreadwrite mfuuid)

add_executable(darkreign WIN32 src/re/dk_standalone_main.cpp)
# Match the pinned PE's stack reserve and commit. Net_trans alone uses 1 MB.
target_link_options(darkreign PRIVATE /STACK:4000000,4000000 /DEBUG /OPT:REF /OPT:ICF)
target_link_libraries(darkreign PRIVATE darkreign-engine)
set_target_properties(darkreign PROPERTIES OUTPUT_NAME dkreign-re)
set(darkreign_executable darkreign)
else()
    target_include_directories(darkreign-engine PUBLIC "${darkreign_runtime_include}")
    target_compile_definitions(darkreign-engine PUBLIC SDL_MAIN_HANDLED DARKREIGN_RUNTIME_DATA=1)
    target_link_libraries(darkreign-engine PUBLIC
        darkreign-zlib104 ${portmaster_sdl} ${portmaster_sdl_mixer} darkreign-libsmacker darkreign-anet)
    if(NOT DARKREIGN_PORTMASTER)
        target_link_libraries(darkreign-engine PUBLIC OpenGL::GL)
    endif()
    if(DARKREIGN_PORTMASTER)
        target_compile_definitions(darkreign-engine PUBLIC DARKREIGN_PORTMASTER=1)
        add_executable(darkreign-portmaster src/re/dk_standalone_main.cpp)
        target_link_libraries(darkreign-portmaster PRIVATE darkreign-engine)
        set_target_properties(darkreign-portmaster PROPERTIES OUTPUT_NAME darkreign.aarch64)
        set(darkreign_executable darkreign-portmaster)
    else()
        add_executable(darkreign src/re/dk_standalone_main.cpp)
        target_link_libraries(darkreign PRIVATE darkreign-engine)
        set_target_properties(darkreign PROPERTIES OUTPUT_NAME dkreign-re)
        set(darkreign_executable darkreign)
    endif()
endif()

# The reconstructed MultiMenu is linked only into the standalone target.
add_library(darkreign-instant-objects OBJECT
    src/re/mm_anet.cpp
    src/re/mm_asvr.cpp
    src/re/mm_chat.cpp
    src/re/mm_inet.cpp
    src/re/mm_instant_button.cpp
    src/re/mm_instant_chat_controls.cpp
    src/re/mm_instant_chat_start.cpp
    src/re/mm_instant_config.cpp
    src/re/mm_instant_desktop.cpp
    src/re/mm_instant_desktop_live.cpp
    src/re/mm_instant_dropdown.cpp
    src/re/mm_instant_edit.cpp
    src/re/mm_instant_entry.cpp
    src/re/mm_instant_lan.cpp
    src/re/mm_instant_io.cpp
    src/re/mm_instant_layers.cpp
    src/re/mm_instant_main_page.cpp
    src/re/mm_instant_map_popup.cpp
    src/re/mm_instant_maps.cpp
    src/re/mm_instant_match.cpp
    src/re/mm_instant_minimap.cpp
    src/re/mm_instant_play_ui.cpp
    src/re/mm_instant_poll.cpp
    src/re/mm_instant_rules.cpp
    src/re/mm_instant_scenario.cpp
    src/re/mm_instant_scrollbox.cpp
    src/re/mm_instant_scrolltext.cpp
    src/re/mm_instant_shared_pages.cpp
    src/re/mm_instant_slider.cpp
    src/re/mm_instant_ui.cpp
    src/re/mm_mouse.cpp)
if(WIN32)
    target_compile_definitions(darkreign-instant-objects PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_definitions(darkreign-instant-objects PRIVATE DARKREIGN_RUNTIME_DATA=1)
    if(DARKREIGN_PORTMASTER)
        target_compile_definitions(darkreign-instant-objects PRIVATE DARKREIGN_PORTMASTER=1)
    endif()
    target_include_directories(darkreign-instant-objects PRIVATE "${darkreign_runtime_include}")
    target_link_libraries(darkreign-instant-objects PRIVATE ${portmaster_sdl})
endif()
target_link_libraries(${darkreign_executable} PRIVATE darkreign-instant-objects)

add_library(darkreign-editor-objects OBJECT
    src/re/me.cpp src/re/me_bigmap.cpp src/re/me_brush.cpp src/re/me_brush_build.cpp
    src/re/me_brush_object.cpp src/re/me_brush_ovl.cpp src/re/me_brush_path.cpp
    src/re/me_brush_region.cpp src/re/me_brush_start.cpp src/re/me_brush_terrain.cpp
    src/re/me_brush_unit.cpp src/re/me_controls.cpp src/re/me_desktop.cpp
    src/re/me_edit.cpp src/re/me_endcond.cpp src/re/me_orders.cpp src/re/me_path.cpp
    src/re/me_main.cpp src/re/me_menu.cpp src/re/me_menu_file.cpp src/re/me_minimap.cpp
    src/re/me_player.cpp src/re/me_stats.cpp src/re/me_terrain.cpp src/re/me_toggle_button.cpp)
if(WIN32)
    target_compile_definitions(darkreign-editor-objects PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
else()
    target_compile_definitions(darkreign-editor-objects PRIVATE DARKREIGN_RUNTIME_DATA=1)
    if(DARKREIGN_PORTMASTER)
        target_compile_definitions(darkreign-editor-objects PRIVATE DARKREIGN_PORTMASTER=1)
    endif()
    target_include_directories(darkreign-editor-objects PRIVATE "${darkreign_runtime_include}")
endif()
target_link_libraries(${darkreign_executable} PRIVATE darkreign-editor-objects)

if(UNIX AND DARKREIGN_PORTMASTER AND DARKREIGN_PORTMASTER_SDL2_TESTS)
    add_executable(test_handheld_input_and_focus ports/portmaster/tests/test_handheld_input_and_focus.cpp)
    target_link_libraries(test_handheld_input_and_focus PRIVATE darkreign-engine
        darkreign-instant-objects darkreign-editor-objects)
    enable_testing()
    add_test(NAME test_handheld_input_and_focus COMMAND test_handheld_input_and_focus)
    add_test(NAME portmaster-touch-release COMMAND test_handheld_input_and_focus --touch)
    foreach(probe IN ITEMS test_main_menu_limit test_handheld_options_live)
        add_executable(${probe} ports/portmaster/tests/${probe}.cpp)
        target_link_libraries(${probe} PRIVATE darkreign-engine
            darkreign-instant-objects darkreign-editor-objects)
    endforeach()
endif()

if(UNIX AND NOT DARKREIGN_PORTMASTER)
    add_executable(re-posix-path-tests tests/re_posix_path_tests.cpp src/re/dk_platform_posix.cpp)
    target_include_directories(re-posix-path-tests PRIVATE src/re)
    enable_testing()
    add_test(NAME re-posix-path-tests COMMAND re-posix-path-tests)
endif()

if(WIN32)
add_executable(re-net-tests tests/re_net_tests.cpp)
target_link_libraries(re-net-tests PRIVATE darkreign-engine darkreign-instant-objects
    darkreign-editor-objects)

add_executable(re-editor-tests
    tests/re_editor_tests.cpp src/re/me_main.cpp src/re/me_font.cpp
    src/re/dk_data.cpp src/re/dk_platform.cpp)
target_include_directories(re-editor-tests PRIVATE src/re)
target_link_libraries(re-editor-tests PRIVATE winmm)
add_executable(re-editor-map-fixture tests/re_editor_map_fixture.cpp)
target_link_libraries(re-editor-map-fixture PRIVATE darkreign-engine darkreign-instant-objects
    darkreign-editor-objects)

add_executable(re-instant-desktop-tests
    tests/re_instant_desktop_tests.cpp src/re/mm_instant_button.cpp src/re/mm_instant_config.cpp
    src/re/mm_instant_desktop.cpp src/re/mm_instant_dropdown.cpp
    src/re/mm_instant_layers.cpp src/re/mm_instant_map_popup.cpp src/re/mm_instant_maps.cpp src/re/mm_instant_match.cpp
    src/re/mm_instant_poll.cpp src/re/mm_instant_rules.cpp src/re/mm_instant_scenario.cpp
    src/re/mm_instant_scrollbox.cpp src/re/mm_instant_scrolltext.cpp src/re/mm_instant_slider.cpp
    src/re/mm_instant_ui.cpp src/re/dk_data.cpp src/re/dk_platform.cpp src/re/str.cpp)
target_include_directories(re-instant-desktop-tests PRIVATE src/re)
target_link_libraries(re-instant-desktop-tests PRIVATE winmm)
target_compile_definitions(re-instant-desktop-tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

add_executable(re-layout-tests tests/re_layout_tests.cpp)
add_executable(re-save-roundtrip-tests tests/re_save_roundtrip_tests.cpp)
target_link_libraries(re-save-roundtrip-tests PRIVATE darkreign-engine darkreign-instant-objects
    darkreign-editor-objects)
add_executable(re-save-overwrite-tests tests/re_save_overwrite_tests.cpp)
target_link_libraries(re-save-overwrite-tests PRIVATE darkreign-engine darkreign-instant-objects
    darkreign-editor-objects)
target_link_libraries(re-layout-tests PRIVATE darkreign-engine darkreign-instant-objects
    darkreign-editor-objects)

add_executable(re-gl-present-tests tests/re_gl_present_tests.cpp)
target_link_libraries(re-gl-present-tests PRIVATE darkreign-engine darkreign-instant-objects
    darkreign-editor-objects)

add_executable(re-dynamic-viewport-tests tests/re_dynamic_viewport_tests.cpp)
target_link_libraries(re-dynamic-viewport-tests PRIVATE darkreign-engine darkreign-instant-objects
    darkreign-editor-objects)

add_executable(dr-asset-dump tools/dr_asset_dump.cpp src/re/dk_data.cpp)
target_include_directories(dr-asset-dump PRIVATE src/re)
target_compile_definitions(dr-asset-dump PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

add_executable(re-standalone-data-tests
    tests/re_standalone_data_tests.cpp src/re/dk_data.cpp src/re/dk_imports.cpp src/re/dk_platform.cpp
    src/re/debug.cpp src/re/genllist.cpp)
target_include_directories(re-standalone-data-tests PRIVATE src/re)
target_link_libraries(re-standalone-data-tests PRIVATE darkreign-anet ws2_32 winmm dbghelp)



get_property(project_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target IN LISTS project_targets)
    get_target_property(kind ${target} TYPE)
    if(kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY|OBJECT_LIBRARY)$")
        target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/permissive->)
        if(NOT target STREQUAL "darkreign-zlib104")
            # Preserve the reconstructed callers' existing CRT buffer and stream contracts.
            target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        endif()
    endif()
endforeach()

enable_testing()
add_test(NAME re-save-overwrite-tests COMMAND re-save-overwrite-tests
    "${CMAKE_CURRENT_BINARY_DIR}/re-save-overwrite-scratch")
add_test(NAME re-dynamic-viewport-tests COMMAND re-dynamic-viewport-tests)
foreach(test IN ITEMS re-layout-tests re-gl-present-tests re-standalone-data-tests re-instant-desktop-tests re-editor-tests re-save-roundtrip-tests)
    add_test(NAME ${test} COMMAND ${test})
endforeach()
# The desktop fixture opens the shipped preview via a repository-relative path.
set_tests_properties(re-instant-desktop-tests PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set(game_runtime "${CMAKE_SOURCE_DIR}/runtime/future-of-war")
add_test(NAME re-net-tests COMMAND re-net-tests "${CMAKE_CURRENT_BINARY_DIR}/re-net-scratch" "${game_runtime}")
add_test(NAME re-editor-map-fixture COMMAND re-editor-map-fixture
    "${game_runtime}" "${CMAKE_CURRENT_BINARY_DIR}/re-editor-map-scratch")
endif()
