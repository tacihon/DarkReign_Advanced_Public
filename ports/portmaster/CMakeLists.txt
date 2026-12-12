cmake_minimum_required(VERSION 3.20)
project(DarkReignPortMaster LANGUAGES C CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    message(FATAL_ERROR "This entry builds aarch64 Linux diagnostics; use the repository root for Windows.")
endif()

include(CTest)
add_subdirectory(data)

add_library(darkreign-portmaster-runtime STATIC
    runtime/asset_path.cpp
    runtime/handheld_input.cpp
    runtime/legacy_address.cpp
    runtime/save_relocation.cpp
    runtime/startup_image.cpp
)
target_compile_features(darkreign-portmaster-runtime PUBLIC cxx_std_20)
target_include_directories(darkreign-portmaster-runtime PUBLIC runtime PRIVATE ../../src/re)
target_link_libraries(darkreign-portmaster-runtime PUBLIC darkreign_portmaster_data)

set(darkreign_engine_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../src/re")
add_library(darkreign-portmaster-engine STATIC
    "${darkreign_engine_dir}/ai.cpp"
    "${darkreign_engine_dir}/ai_aip_registry.cpp"
    "${darkreign_engine_dir}/ai_match.cpp"
    "${darkreign_engine_dir}/ai_parts.cpp"
    "${darkreign_engine_dir}/ai_team.cpp"
    "${darkreign_engine_dir}/aibuild.cpp"
    "${darkreign_engine_dir}/aip.cpp"
    "${darkreign_engine_dir}/ap.cpp"
    "${darkreign_engine_dir}/cre.cpp"
    "${darkreign_engine_dir}/anim.cpp"
    "${darkreign_engine_dir}/blend.cpp"
    "${darkreign_engine_dir}/bmp.cpp"
    "${darkreign_engine_dir}/cfile.cpp"
    "${darkreign_engine_dir}/genllist.cpp"
    "${darkreign_engine_dir}/linklist.cpp"
    "${darkreign_engine_dir}/squad.cpp"
    "${darkreign_engine_dir}/target.cpp"
    "${darkreign_engine_dir}/partid.cpp"
    "${darkreign_engine_dir}/fog.cpp"
    "${darkreign_engine_dir}/grassfire.cpp"
    "${darkreign_engine_dir}/crc32.cpp"
    "${darkreign_engine_dir}/damage.cpp"
    "${darkreign_engine_dir}/effects.cpp"
    "${darkreign_engine_dir}/endcond.cpp"
    "${darkreign_engine_dir}/endcond_actor_criteria.cpp"
    "${darkreign_engine_dir}/endcond_dead_items.cpp"
    "${darkreign_engine_dir}/endcond_region_criteria.cpp"
    "${darkreign_engine_dir}/endcond_scheduler.cpp"
    "${darkreign_engine_dir}/endcond_victory_counts.cpp"
    "${darkreign_engine_dir}/build.cpp"
    "${darkreign_engine_dir}/buildid.cpp"
    "${darkreign_engine_dir}/ovl.cpp"
    "${darkreign_engine_dir}/expl.cpp"
    "${darkreign_engine_dir}/hlthexpl.cpp"
    "${darkreign_engine_dir}/geom.cpp"
    "${darkreign_engine_dir}/id.cpp"
    "${darkreign_engine_dir}/orders.cpp"
    "${darkreign_engine_dir}/igizone.cpp"
    "${darkreign_engine_dir}/igiinit.cpp"
    "${darkreign_engine_dir}/igievnt.cpp"
    "${darkreign_engine_dir}/line.cpp"
    "${darkreign_engine_dir}/map.cpp"
    "${darkreign_engine_dir}/mapgrid.cpp"
    "${darkreign_engine_dir}/iterate.cpp"
    "${darkreign_engine_dir}/mlstring.cpp"
    "${darkreign_engine_dir}/mm_instant_maps.cpp"
    "${darkreign_engine_dir}/mp_teams.cpp"
    "${darkreign_engine_dir}/pack.cpp"
    "${darkreign_engine_dir}/packman.cpp"
    "${darkreign_engine_dir}/palstuff.cpp"
    "${darkreign_engine_dir}/parts.cpp"
    "${darkreign_engine_dir}/parse_it.cpp"
    "${darkreign_engine_dir}/prereq.cpp"
    "${darkreign_engine_dir}/region.cpp"
    "${darkreign_engine_dir}/path.cpp"
    "${darkreign_engine_dir}/pathsrch.cpp"
    "${darkreign_engine_dir}/pathsrch_astar.cpp"
    "${darkreign_engine_dir}/pathsrch_move.cpp"
    "${darkreign_engine_dir}/pathsrch_process.cpp"
    "${darkreign_engine_dir}/pathsrch_queue.cpp"
    "${darkreign_engine_dir}/pathsrch_trace.cpp"
    "${darkreign_engine_dir}/pathsrch_unit.cpp"
    "${darkreign_engine_dir}/priqueue.cpp"
    "${darkreign_engine_dir}/random.cpp"
    "${darkreign_engine_dir}/schedule.cpp"
    "${darkreign_engine_dir}/sortlist.cpp"
    "${darkreign_engine_dir}/save.cpp"
    "${darkreign_engine_dir}/saveblk.cpp"
    "${darkreign_engine_dir}/saveget.cpp"
    "${darkreign_engine_dir}/saveptr.cpp"
    "${darkreign_engine_dir}/seemap.cpp"
    "${darkreign_engine_dir}/shell_chunks.cpp"
    "${darkreign_engine_dir}/sortdisp.cpp"
    "${darkreign_engine_dir}/stratmap.cpp"
    "${darkreign_engine_dir}/str.cpp"
    "${darkreign_engine_dir}/sprite.cpp"
    "${darkreign_engine_dir}/syncstr.cpp"
    "${darkreign_engine_dir}/team.cpp"
    "${darkreign_engine_dir}/terrain.cpp"
    "${darkreign_engine_dir}/textfile.cpp"
    "${darkreign_engine_dir}/tfbuild.cpp"
    "${darkreign_engine_dir}/tfendcnd.cpp"
    "${darkreign_engine_dir}/tfgen.cpp"
    "${darkreign_engine_dir}/tfovl.cpp"
    "${darkreign_engine_dir}/tfparse.cpp"
    "${darkreign_engine_dir}/tfscen.cpp"
    "${darkreign_engine_dir}/tftact.cpp"
    "${darkreign_engine_dir}/tfunit.cpp"
    "${darkreign_engine_dir}/tfweapon.cpp"
    "${darkreign_engine_dir}/tile.cpp"
    "${darkreign_engine_dir}/timer.cpp"
    "${darkreign_engine_dir}/trail.cpp"
    "${darkreign_engine_dir}/unitact.cpp"
    "${darkreign_engine_dir}/unitinit.cpp"
    "${darkreign_engine_dir}/unitlist.cpp"
    "${darkreign_engine_dir}/unitmove.cpp"
    "${darkreign_engine_dir}/unitproc.cpp"
    "${darkreign_engine_dir}/unitid.cpp"
    "${darkreign_engine_dir}/unitmisc.cpp"
    "${darkreign_engine_dir}/weapon.cpp"
    runtime/engine_platform.cpp
    runtime/ini_profile.cpp
    runtime/tactics_setup.cpp
    runtime/unit_postprocess.cpp
    runtime/user_profile.cpp
)
target_compile_definitions(darkreign-portmaster-engine PUBLIC DARKREIGN_PORTMASTER DARKREIGN_RUNTIME_DATA)
target_include_directories(darkreign-portmaster-engine PUBLIC "${darkreign_engine_dir}")
target_link_libraries(darkreign-portmaster-engine PUBLIC darkreign-portmaster-runtime)

add_executable(native-core-probe tests/native_core_probe.cpp)
target_link_libraries(native-core-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-parser-probe tests/native_parser_probe.cpp)
target_link_libraries(native-parser-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-general-rules-probe tests/native_general_rules_probe.cpp)
target_link_libraries(native-general-rules-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-scenario-probe tests/native_scenario_probe.cpp)
target_link_libraries(native-scenario-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-map-terrain-probe tests/native_map_terrain_probe.cpp)
target_link_libraries(native-map-terrain-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-palstuff-probe tests/native_palstuff_probe.cpp)
target_link_libraries(native-palstuff-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-settings-probe tests/native_settings_probe.cpp)
target_link_libraries(native-settings-probe PRIVATE darkreign-portmaster-engine)
add_executable(base-bootstrap-probe tests/base_bootstrap_probe.cpp)
target_link_libraries(base-bootstrap-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-igi-zone-probe tests/native_igi_zone_probe.cpp)
target_link_libraries(native-igi-zone-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-tile-probe tests/native_tile_probe.cpp)
target_link_libraries(native-tile-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-blend-probe tests/native_blend_probe.cpp)
target_link_libraries(native-blend-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-team-probe tests/native_team_probe.cpp)
target_link_libraries(native-team-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-terrain-probe tests/native_terrain_probe.cpp)
target_link_libraries(native-terrain-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-sprite-probe tests/native_sprite_probe.cpp)
target_link_libraries(native-sprite-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-effect-rules-probe tests/native_effect_rules_probe.cpp)
target_link_libraries(native-effect-rules-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-damage-rules-probe tests/native_damage_rules_probe.cpp)
target_link_libraries(native-damage-rules-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-animation-rules-probe tests/native_animation_rules_probe.cpp)
target_link_libraries(native-animation-rules-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-explosion-rules-probe tests/native_explosion_rules_probe.cpp)
target_link_libraries(native-explosion-rules-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-unit-type-registry-probe tests/native_unit_type_registry_probe.cpp)
target_link_libraries(native-unit-type-registry-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-weapon-definition-probe tests/native_weapon_definition_probe.cpp)
target_link_libraries(native-weapon-definition-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-type-registry-probe tests/native_building_type_registry_probe.cpp)
target_link_libraries(native-building-type-registry-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-id-probe tests/native_building_id_probe.cpp)
target_link_libraries(native-building-id-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-actor-pool-probe tests/native_building_actor_pool_probe.cpp)
target_link_libraries(native-building-actor-pool-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-actor-init-probe tests/native_building_actor_init_probe.cpp)
target_link_libraries(native-building-actor-init-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-site-probe tests/native_building_site_probe.cpp)
target_link_libraries(native-building-site-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-enrollment-probe tests/native_building_enrollment_probe.cpp)
target_link_libraries(native-building-enrollment-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-completion-probe tests/native_building_completion_probe.cpp)
target_link_libraries(native-building-completion-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-active-unit-probe tests/native_building_active_unit_probe.cpp)
target_link_libraries(native-building-active-unit-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-idle-animation-probe tests/native_building_idle_animation_probe.cpp)
target_link_libraries(native-building-idle-animation-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-transport-lookup-probe tests/native_building_transport_lookup_probe.cpp)
target_link_libraries(native-building-transport-lookup-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-minimap-probe tests/native_building_minimap_probe.cpp)
target_link_libraries(native-building-minimap-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-construct-queue-probe tests/native_construct_queue_probe.cpp)
target_link_libraries(native-construct-queue-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-ai-construction-probe tests/native_ai_construction_probe.cpp)
target_link_libraries(native-ai-construction-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-region-probe tests/native_region_probe.cpp)
target_link_libraries(native-region-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-endcond-ownership-probe tests/native_endcond_ownership_probe.cpp)
target_link_libraries(native-endcond-ownership-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-endcond-evaluator-probe tests/native_endcond_evaluator_probe.cpp)
target_link_libraries(native-endcond-evaluator-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-endcond-region-criteria-probe tests/native_endcond_region_criteria_probe.cpp)
target_link_libraries(native-endcond-region-criteria-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-endcond-victory-counts-probe tests/native_endcond_victory_counts_probe.cpp)
target_link_libraries(native-endcond-victory-counts-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-endcond-dead-items-probe tests/native_endcond_dead_items_probe.cpp)
target_link_libraries(native-endcond-dead-items-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-condition-parser-probe tests/native_condition_parser_probe.cpp)
target_link_libraries(native-condition-parser-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-iparse-aip-probe tests/native_iparse_aip_probe.cpp)
target_link_libraries(native-iparse-aip-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-aip-probe tests/native_aip_probe.cpp)
target_link_libraries(native-aip-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-aibuild-program-probe tests/native_aibuild_program_probe.cpp)
target_link_libraries(native-aibuild-program-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-aibuild-enrollment-probe tests/native_aibuild_enrollment_probe.cpp)
target_link_libraries(native-aibuild-enrollment-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-stratmap-probe tests/native_stratmap_probe.cpp)
target_link_libraries(native-stratmap-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-igi-global-probe tests/native_igi_global_probe.cpp)
target_link_libraries(native-igi-global-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-grassfire-probe tests/native_grassfire_probe.cpp)
target_link_libraries(native-grassfire-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-ai-team-lifecycle-probe tests/native_ai_team_lifecycle_probe.cpp)
target_link_libraries(native-ai-team-lifecycle-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-ai-parts-probe tests/native_ai_parts_probe.cpp)
target_link_libraries(native-ai-parts-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-unit-morph-probe tests/native_unit_morph_probe.cpp)
target_link_libraries(native-unit-morph-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-path-queue-probe tests/native_path_queue_probe.cpp)
target_link_libraries(native-path-queue-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-path-pool-probe tests/native_path_pool_probe.cpp)
target_link_libraries(native-path-pool-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-live-path-probe tests/native_live_path_probe.cpp)
target_link_libraries(native-live-path-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-schedule-cleanup-probe tests/native_schedule_cleanup_probe.cpp)
target_link_libraries(native-schedule-cleanup-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-special-forces-probe tests/native_special_forces_probe.cpp)
target_link_libraries(native-special-forces-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-prereq-probe tests/native_prereq_probe.cpp)
target_link_libraries(native-prereq-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-unit-id-probe tests/native_unit_id_probe.cpp)
target_link_libraries(native-unit-id-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-unit-actor-probe tests/native_unit_actor_probe.cpp)
target_link_libraries(native-unit-actor-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-building-equivalence-probe tests/native_building_equivalence_probe.cpp)
target_link_libraries(native-building-equivalence-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-waypoint-probe tests/native_waypoint_probe.cpp)
target_link_libraries(native-waypoint-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-seemap-probe tests/native_seemap_probe.cpp)
target_link_libraries(native-seemap-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-overlay-footprint-probe tests/native_overlay_footprint_probe.cpp)
target_link_libraries(native-overlay-footprint-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-fog-probe tests/native_fog_probe.cpp)
target_link_libraries(native-fog-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-fog-sweep-probe tests/native_fog_sweep_probe.cpp)
target_link_libraries(native-fog-sweep-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-fog-building-probe tests/native_fog_building_probe.cpp)
target_link_libraries(native-fog-building-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-mapgrid-probe tests/native_mapgrid_probe.cpp)
target_link_libraries(native-mapgrid-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-instant-maps-probe tests/native_instant_maps_probe.cpp)
target_link_libraries(native-instant-maps-probe PRIVATE darkreign-portmaster-engine)
add_executable(native-instant-map-popup-probe tests/native_instant_map_popup_probe.cpp)
target_link_libraries(native-instant-map-popup-probe PRIVATE darkreign-portmaster-engine)
add_executable(shell-chunks-probe tests/shell_chunks_probe.cpp)
target_link_libraries(shell-chunks-probe PRIVATE darkreign-portmaster-engine)
set(DARKREIGN_TEST_GAMEDATA "" CACHE PATH "Optional private stock asset root")
if(DARKREIGN_TEST_GAMEDATA)
    add_test(NAME native-core-probe COMMAND native-core-probe "${DARKREIGN_TEST_GAMEDATA}")
endif()

add_executable(darkreign-platform-probe tests/platform_probe.c)
target_compile_features(darkreign-platform-probe PRIVATE c_std_11)
add_test(NAME darkreign-platform-probe COMMAND darkreign-platform-probe)

add_executable(legacy-abi-probe tests/legacy_abi_probe.cpp)
target_include_directories(legacy-abi-probe PRIVATE ../../src/re)
target_link_libraries(legacy-abi-probe PRIVATE darkreign-portmaster-runtime)
add_test(NAME legacy-abi-probe COMMAND legacy-abi-probe)

add_executable(asset-path-probe tests/asset_path_probe.cpp)
target_link_libraries(asset-path-probe PRIVATE darkreign-portmaster-runtime)
add_test(NAME asset-path-probe COMMAND asset-path-probe)

add_executable(handheld-input-probe tests/handheld_input_probe.cpp)
target_link_libraries(handheld-input-probe PRIVATE darkreign-portmaster-runtime)
add_test(NAME handheld-input-probe COMMAND handheld-input-probe)

option(DARKREIGN_PORTMASTER_SDL_PROBES "Build diagnostics requiring shared SDL2" OFF)
if(DARKREIGN_PORTMASTER_SDL_PROBES)
    add_subdirectory(graphics)
    add_library(darkreign-portmaster-sdl-input STATIC runtime/sdl_input.cpp)
    target_link_libraries(darkreign-portmaster-sdl-input PUBLIC darkreign-portmaster-runtime darkreign-portmaster-sdl)
    add_executable(sdl-input-probe tests/sdl_input_probe.cpp)
    target_link_libraries(sdl-input-probe PRIVATE darkreign-portmaster-sdl-input)
    set_target_properties(sdl-input-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_test(NAME sdl-input-probe COMMAND sdl-input-probe)
    add_library(darkreign-portmaster-graph STATIC
        "${darkreign_engine_dir}/display.cpp"
        "${darkreign_engine_dir}/swave.cpp"
        "${darkreign_engine_dir}/phaseeff.cpp"
        "${darkreign_engine_dir}/vortex.cpp"
        "${darkreign_engine_dir}/blip.cpp"
        "${darkreign_engine_dir}/igidisp.cpp"
        "${darkreign_engine_dir}/backbuf.cpp"
        "${darkreign_engine_dir}/cursor.cpp"
        "${darkreign_engine_dir}/edit.cpp"
        "${darkreign_engine_dir}/font.cpp"
        "${darkreign_engine_dir}/graph.cpp"
        "${darkreign_engine_dir}/graph_blit.cpp"
        "${darkreign_engine_dir}/slist.cpp"
    )
    target_link_libraries(darkreign-portmaster-graph PUBLIC darkreign-portmaster-engine darkreign-portmaster-video)
    add_executable(native-graph-probe tests/native_graph_probe.cpp)
    target_link_libraries(native-graph-probe PRIVATE darkreign-portmaster-graph)
    add_executable(native-igi-display-startup-probe tests/native_igi_display_startup_probe.cpp)
    target_link_libraries(native-igi-display-startup-probe PRIVATE darkreign-portmaster-graph)
    set_target_properties(native-igi-display-startup-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    set_target_properties(native-graph-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-overlay-rules-probe tests/native_overlay_rules_probe.cpp)
    target_link_libraries(native-overlay-rules-probe PRIVATE darkreign-portmaster-graph)
    set_target_properties(native-overlay-rules-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-sortdisp-probe tests/native_sortdisp_probe.cpp)
    target_link_libraries(native-sortdisp-probe PRIVATE darkreign-portmaster-graph)
    set_target_properties(native-sortdisp-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-overlay-actor-probe tests/native_overlay_actor_probe.cpp)
    target_link_libraries(native-overlay-actor-probe PRIVATE darkreign-portmaster-graph)
    set_target_properties(native-overlay-actor-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-overlay-animation-probe tests/native_overlay_animation_probe.cpp)
    target_link_libraries(native-overlay-animation-probe PRIVATE darkreign-portmaster-graph)
    set_target_properties(native-overlay-animation-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_library(darkreign-portmaster-game-input STATIC
        runtime/game_input.cpp
        "${darkreign_engine_dir}/event.cpp"
        "${darkreign_engine_dir}/key.cpp"
        "${darkreign_engine_dir}/mouse.cpp"
    )
    target_link_libraries(darkreign-portmaster-game-input PUBLIC
        darkreign-portmaster-engine darkreign-portmaster-sdl-input darkreign-portmaster-video)
    target_link_libraries(darkreign-portmaster-graph PUBLIC darkreign-portmaster-game-input)
    add_library(darkreign-portmaster-redwin STATIC "${darkreign_engine_dir}/shell_redwin.cpp")
    target_link_libraries(darkreign-portmaster-redwin PUBLIC darkreign-portmaster-game-input darkreign-portmaster-graph)
endif()

option(DARKREIGN_PORTMASTER_ENGINE_AUDIO "Build the translated game sound layer with SDL2_mixer" OFF)
set(DARKREIGN_MIXER_INCLUDE "" CACHE PATH "Optional SDL2_mixer headers for a private cross build")
set(DARKREIGN_MIXER_LIBRARY "" CACHE FILEPATH "Optional device SDL2_mixer link fixture")
if(DARKREIGN_PORTMASTER_ENGINE_AUDIO)
    if(DARKREIGN_MIXER_INCLUDE AND DARKREIGN_MIXER_LIBRARY AND TARGET darkreign-portmaster-sdl)
        add_library(darkreign_portmaster_mixer_fixture SHARED IMPORTED)
        set_target_properties(darkreign_portmaster_mixer_fixture PROPERTIES
            IMPORTED_LOCATION "${DARKREIGN_MIXER_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${DARKREIGN_MIXER_INCLUDE}")
        set(engine_audio_libs darkreign-portmaster-sdl darkreign_portmaster_mixer_fixture)
    elseif(DARKREIGN_MIXER_INCLUDE OR DARKREIGN_MIXER_LIBRARY)
        message(FATAL_ERROR "Set both mixer diagnostics inputs and enable the shared SDL probes")
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(DARKREIGN_AUDIO_SDL2 REQUIRED IMPORTED_TARGET sdl2>=2.0.18)
        pkg_check_modules(DARKREIGN_AUDIO_MIXER REQUIRED IMPORTED_TARGET SDL2_mixer>=2.0.2)
        set(engine_audio_libs PkgConfig::DARKREIGN_AUDIO_SDL2 PkgConfig::DARKREIGN_AUDIO_MIXER)
    endif()
    add_library(darkreign-portmaster-sound STATIC
        "${darkreign_engine_dir}/codemsg.cpp"
        "${darkreign_engine_dir}/gamemsg.cpp"
        "${darkreign_engine_dir}/sound.cpp"
        media/audio_backend.cpp
        runtime/scenario_messages.cpp
    )
    target_compile_definitions(darkreign-portmaster-sound PRIVATE DARKREIGN_PORTMASTER_AUDIO)
    target_include_directories(darkreign-portmaster-sound PUBLIC media)
    target_link_libraries(darkreign-portmaster-sound PUBLIC darkreign-portmaster-engine ${engine_audio_libs})
    add_executable(native-sound-probe tests/native_sound_probe.cpp)
    add_executable(native-sound-reload-probe tests/native_sound_reload_probe.cpp)
    target_link_libraries(native-sound-reload-probe PRIVATE darkreign-portmaster-sound)
    set_target_properties(native-sound-reload-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-game-message-probe tests/native_game_message_probe.cpp)
    target_link_libraries(native-game-message-probe PRIVATE darkreign-portmaster-sound)
    set_target_properties(native-game-message-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-game-message-trigger-probe tests/native_game_message_trigger_probe.cpp)
    target_link_libraries(native-game-message-trigger-probe PRIVATE darkreign-portmaster-sound)
    set_target_properties(native-game-message-trigger-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-unit-rules-probe tests/native_unit_rules_probe.cpp)
    target_link_libraries(native-unit-rules-probe PRIVATE darkreign-portmaster-sound)
    set_target_properties(native-unit-rules-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    target_link_libraries(native-sound-probe PRIVATE darkreign-portmaster-sound)
    set_target_properties(native-sound-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
endif()

option(DARKREIGN_PORTMASTER_SHELL_SERVICES "Build ARM REDWIN/REDSMK runtime services and the stock media probe" OFF)
if(DARKREIGN_PORTMASTER_SHELL_SERVICES)
    if(NOT TARGET darkreign-portmaster-sound OR NOT TARGET darkreign-portmaster-redwin)
        message(FATAL_ERROR "Shell services require engine audio and SDL targets")
    endif()
    set(MEDIA_SMK ON)
    set(MEDIA_MIXER OFF)
    set(MEDIA_AUDIO_BACKEND OFF)
    set(MEDIA_MOVIE_BACKEND ON)
    add_subdirectory(media)
    add_library(darkreign-portmaster-shell-services STATIC
        "${darkreign_engine_dir}/briefing.cpp"
        "${darkreign_engine_dir}/mm_instant_button.cpp"
        "${darkreign_engine_dir}/mm_instant_chat_controls.cpp"
        "${darkreign_engine_dir}/mm_instant_config.cpp"
        "${darkreign_engine_dir}/mm_instant_desktop.cpp"
        "${darkreign_engine_dir}/mm_instant_desktop_live.cpp"
        "${darkreign_engine_dir}/mm_instant_dropdown.cpp"
        "${darkreign_engine_dir}/mm_instant_edit.cpp"
        "${darkreign_engine_dir}/mm_instant_entry.cpp"
        "${darkreign_engine_dir}/mm_instant_layers.cpp"
        "${darkreign_engine_dir}/mm_instant_map_popup.cpp"
        "${darkreign_engine_dir}/mm_instant_match.cpp"
        "${darkreign_engine_dir}/mm_instant_minimap.cpp"
        "${darkreign_engine_dir}/mm_instant_play_ui.cpp"
        "${darkreign_engine_dir}/mm_instant_poll.cpp"
        "${darkreign_engine_dir}/mm_instant_rules.cpp"
        "${darkreign_engine_dir}/mm_instant_scenario.cpp"
        "${darkreign_engine_dir}/mm_instant_scrollbox.cpp"
        "${darkreign_engine_dir}/mm_instant_scrolltext.cpp"
        "${darkreign_engine_dir}/mm_instant_slider.cpp"
        "${darkreign_engine_dir}/mm_instant_ui.cpp"
        "${darkreign_engine_dir}/shell.cpp"
        "${darkreign_engine_dir}/shell_redsmk.cpp"
        runtime/shell_input.cpp
        runtime/shell_dispatch.cpp
        runtime/shell_session.cpp
    )
    target_compile_definitions(darkreign-portmaster-shell-services PUBLIC DARKREIGN_PORTMASTER_MOVIES)
    target_link_libraries(darkreign-portmaster-shell-services PUBLIC
        darkreign-portmaster-sound darkreign-portmaster-redwin darkreign_portmaster_movie)
    foreach(probe IN ITEMS
        native-scenario-probe native-map-terrain-probe base-bootstrap-probe native-team-probe
        native-blend-probe native-terrain-probe native-sprite-probe native-effect-rules-probe
        native-damage-rules-probe native-animation-rules-probe native-explosion-rules-probe
        native-unit-type-registry-probe native-weapon-definition-probe
        native-building-type-registry-probe native-building-actor-pool-probe native-building-site-probe
        native-building-actor-init-probe native-building-enrollment-probe native-building-completion-probe
        native-building-active-unit-probe native-building-transport-lookup-probe
        native-building-idle-animation-probe native-building-minimap-probe native-construct-queue-probe
        native-ai-construction-probe native-endcond-ownership-probe native-endcond-evaluator-probe
        native-endcond-dead-items-probe native-condition-parser-probe native-aip-probe
        native-aibuild-program-probe native-aibuild-enrollment-probe native-stratmap-probe
        native-igi-global-probe native-grassfire-probe native-ai-team-lifecycle-probe native-ai-parts-probe
        native-unit-morph-probe native-path-queue-probe native-path-pool-probe native-live-path-probe
        native-special-forces-probe native-prereq-probe native-unit-actor-probe
        native-building-equivalence-probe native-seemap-probe native-overlay-footprint-probe
        native-fog-probe native-fog-sweep-probe native-fog-building-probe native-mapgrid-probe
        native-graph-probe native-igi-display-startup-probe native-overlay-rules-probe native-sortdisp-probe
        native-overlay-actor-probe native-overlay-animation-probe
        native-game-message-probe native-game-message-trigger-probe native-unit-rules-probe
    )
        target_link_libraries(${probe} PRIVATE darkreign-portmaster-shell-services)
        set_target_properties(${probe} PROPERTIES SKIP_BUILD_RPATH TRUE)
    endforeach()
    target_link_libraries(native-settings-probe PRIVATE darkreign-portmaster-shell-services)
    add_executable(native-mm-widget-layout-probe tests/native_mm_widget_layout_probe.cpp)
    target_link_libraries(native-mm-widget-layout-probe PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(native-mm-widget-layout-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    set_target_properties(native-settings-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(save-wire-probe tests/save_wire_probe.cpp)
    target_link_libraries(save-wire-probe PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(save-wire-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-shell-media-probe tests/native_shell_media_probe.cpp)
    target_link_libraries(native-shell-media-probe PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(native-shell-media-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-stock-shell-probe tests/native_stock_shell_probe.cpp)
    target_link_libraries(native-stock-shell-probe PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(native-stock-shell-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-m01f-gameplay-probe tests/native_m01f_gameplay_probe.cpp)
    target_link_libraries(native-m01f-gameplay-probe PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(native-m01f-gameplay-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-frontend-display tests/native_frontend_display.cpp)
    target_link_libraries(native-frontend-display PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(native-frontend-display PROPERTIES SKIP_BUILD_RPATH TRUE)

    add_executable(darkreign-portmaster runtime/main.cpp)
    target_link_libraries(darkreign-portmaster PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(darkreign-portmaster PROPERTIES
        OUTPUT_NAME darkreign.aarch64 SKIP_BUILD_RPATH TRUE)

    add_executable(native-map-view-probe tests/native_map_view_probe.cpp)
    target_link_libraries(native-map-view-probe PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(native-map-view-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-ap-startup-probe tests/native_ap_startup_probe.cpp)
    target_link_libraries(native-ap-startup-probe PRIVATE darkreign-portmaster-shell-services)
    set_target_properties(native-ap-startup-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-building-rules-probe tests/native_building_rules_probe.cpp)
    target_link_libraries(native-building-rules-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-building-rules-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-part-actor-probe tests/native_part_actor_probe.cpp)
    target_link_libraries(native-part-actor-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-part-actor-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-unit-new-at-probe tests/native_unit_new_at_probe.cpp)
    target_link_libraries(native-unit-new-at-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-unit-new-at-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-secondary-order-probe tests/native_secondary_order_probe.cpp)
    target_link_libraries(native-secondary-order-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-secondary-order-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-ground-step-probe tests/native_ground_step_probe.cpp)
    target_link_libraries(native-ground-step-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-ground-step-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-unit-location-probe tests/native_unit_location_probe.cpp)
    target_link_libraries(native-unit-location-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-unit-location-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-mp-starting-units-probe tests/native_mp_starting_units_probe.cpp)
    target_link_libraries(native-mp-starting-units-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-mp-starting-units-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-ai-match-probe tests/native_ai_match_probe.cpp)
    target_link_libraries(native-ai-match-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-ai-match-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-unit-list-probe tests/native_unit_list_probe.cpp)
    target_link_libraries(native-unit-list-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-unit-list-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-igi-event-probe tests/native_igi_event_probe.cpp)
    target_link_libraries(native-igi-event-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-igi-event-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
    add_executable(native-transport-trail-probe tests/native_transport_trail_probe.cpp)
    target_link_libraries(native-transport-trail-probe PRIVATE darkreign-portmaster-sound darkreign-portmaster-graph)
    set_target_properties(native-transport-trail-probe PROPERTIES SKIP_BUILD_RPATH TRUE)
endif()
