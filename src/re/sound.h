#pragma once

#include "dk_structs.h"

namespace dk {

struct SoundDriver;
struct SoundVoice;

void Sound_ClearInitialisedEffects();
void Sound_InitEffect(SOUND_EFFECT* effect, const char* name, std::int32_t volume);
void Sound_ClearEffect(SOUND_EFFECT* effect);
void Sound_SetEffectLooping(SOUND_EFFECT* effect, std::int32_t loops);
bool Sound_StopEffect(const SOUND_EFFECT* effect);
bool Sound_StopAllVoices();
bool Sound_IsClearedEffect(const SOUND_EFFECT* effect);
std::int32_t Sound_StartCacheEffect(std::int32_t slot, SoundVoice* voice, std::int32_t volume,
    std::int32_t owner, std::int32_t priority, std::int32_t id, std::int32_t loops, std::int32_t pan);
std::int32_t Sound_GetFreeVoice(std::int32_t priority);
std::int32_t Sound_PlaySoundEffect(const SOUND_EFFECT* effect, std::int32_t owner,
    std::int32_t volume, std::int32_t priority, std::int32_t pan);
std::int32_t Sound_HitCache(SOUND_ASSET* asset);
std::int32_t Sound_Effect(const SOUND_EFFECT* effect, std::int32_t owner);
std::int32_t Sound_VoiceEffect(const SOUND_EFFECT* effect, std::int32_t owner);
std::int32_t Sound_MusicEffect(const SOUND_EFFECT* effect, std::int32_t owner);
std::int32_t Sound_GetReserved(RESERVED_VOICE* reserved);
void Sound_ReleaseReserved(RESERVED_VOICE* reserved);
std::int32_t Sound_PlayReserved(const RESERVED_VOICE* reserved, const SOUND_EFFECT* effect);
std::int32_t Sound_QueueReserved(RESERVED_VOICE* reserved, const SOUND_EFFECT* effect);
std::int32_t Sound_UpdateReserved(RESERVED_VOICE* reserved);
void Sound_SetDigitalVolume(std::int32_t volume);
std::int32_t Sound_GetDigitalVolume();
void Sound_SetVoiceVolume(std::int32_t volume);
std::int32_t Sound_GetVoiceVolume();
SoundDriver* Sound_GetDriver();
std::uint32_t Sound_CdTrack();
std::uint32_t Sound_GetCDTrackCount();
void Sound_SetCdVolume(std::int32_t volume);
std::int32_t Sound_GetCdVolume();
void Sound_SetMinCDTrack(std::uint32_t track);
std::uint32_t Sound_PlayCD(std::uint32_t track);
void Sound_StopCD();
void Sound_CheckCD();
std::int32_t Sound_CheckCDIdentification();
void Sound_SetMaxCache(std::int32_t bytes);
void Sound_ClearSfxKnowledge();
void Sound_SetPackClass(const std::int32_t* primary, const std::int32_t* alternate);
std::uint8_t Sound_DigitalOn();
bool Sound_RedbookOn();
char* Sound_DriverString();
std::int32_t Sound_WaveOutOpen(SoundDriver** driver, std::uint32_t rate,
    std::int16_t bits, std::int16_t channels);
std::int32_t Sound_Init(std::int32_t digital, std::int32_t cd);
void Sound_Close();

} // namespace dk
