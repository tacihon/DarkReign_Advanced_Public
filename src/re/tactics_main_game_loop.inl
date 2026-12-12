Tactics_InitGameSpecifics();
if (current_video_state() == 0) {
    Sound_StopAllVoices();
    Graph_ScreenClear();
    Tactics_CloseGameSpecifics();
    return;
}
#if defined(DARKREIGN_STANDALONE)
standalone_startup_stage("Tactics_MainGameLoop: scenario initialized");
standalone_startup_stage(string_at(0x0074E718U));
standalone_startup_stage(definition_root());
#endif
current_video_state() = 3;
const auto multiplayer = orig_fn<int (__fastcall*)()>(0x0058D400U);
while (current_video_state() == 3 || current_video_state() == 4) {
    frame_interval() = 1000 / speed();
    auto* const timing = game_timing();
    if (advance_game_clock(timing[0])) {
        ++timing[0];
        timing_fields()[1] = std::bit_cast<int>(Timer_get_ms() - static_cast<unsigned>(timing_fields()[0]));
        timing_fields()[0] = std::bit_cast<int>(Timer_get_ms());
        if (menu_flag_b() && multiplayer()) orig_fn<void (__fastcall*)()>(0x0058CAA0U)();
        if (current_video_state() != 4 && !menu_flag_b() &&
            (multiplayer() || !IGI_IsPopupWindowActive())) {
#if !defined(DARKREIGN_RUNTIME_DATA)
            const auto start = profile_tick();
#endif
            Tactics_GamePlay();
#if !defined(DARKREIGN_RUNTIME_DATA)
            profile_report(1, 0x005C62B0U, profile_tick() - start);
            if (mono_active() && advance_profile(gameplay_profile())) {
                profile_print(10, 0, profile_format(0x00615938U, 0x005C62BCU, std::bit_cast<int>(gameplay_profile()[2])));
            }
#endif
        }
    } else {
        timing[3] = timing[2];
        const auto filtered = (240U * static_cast<unsigned>(timing[1]) + (static_cast<unsigned>(timing[0]) << 12)) >> 8;
        timing[1] = static_cast<int>(filtered);
        timing[2] = static_cast<int>((std::min)(filtered >> 8, 2U));
        if (timing[3] != timing[2]) {
#if !defined(DARKREIGN_RUNTIME_DATA)
            if (mono_active()) profile_print(79, 0, profile_format(0x006159B0U, 0x005C62C8U, timing[2]));
#endif
            orig_fn<void (__fastcall*)(int)>(0x004AD380U)(timing[2]);
        }
        timing[0] = 0;
#if !defined(DARKREIGN_RUNTIME_DATA)
        const auto start = profile_tick();
#endif
        Tactics_UpdateDisplay();
#if !defined(DARKREIGN_RUNTIME_DATA)
        profile_report(2, 0x005C62CCU, profile_tick() - start);
        if (mono_active()) {
            if (advance_profile(display_profile())) {
                profile_print(0, 0, profile_format(0x00615928U, 0x005C62D4U, std::bit_cast<int>(display_profile()[2])));
            }
            profile_print(20, 0, string_at(0x005C62E0U));
        }
#endif
    }
    orig_fn<void (__fastcall*)()>(0x004BFDD0U)();
    if (!Tactics_ProcessWinMessages()) current_video_state() = 6;
}
orig_fn<void (__fastcall*)()>(0x00586E40U)();
Sound_StopAllVoices();
Graph_ScreenClear();
Tactics_CloseGameSpecifics();
