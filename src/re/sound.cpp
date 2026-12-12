#include "sound.h"
#include "dk_globals.h"
#include "dk_data.h"
#include "audio_backend.h"
#include "debug.h"
#include "error.h"
#include "shell_cdrom.h"
#include "tlog.h"

#include "packman.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace dk {

struct SOUND_ASSET {
    std::uint8_t failed;
    std::uint32_t uses;
    std::int32_t bytes;
    char* name;
    PackManFastFile file;
    std::uint32_t last_play_ms;
    std::uint32_t last_volume;
    SOUND_ASSET* next;
};

struct SoundVoice {
    std::int32_t channel;
    SOUND_ASSET* asset;
    std::int32_t owner;
    std::int32_t priority;
    std::int32_t effect_id;
    std::uint8_t reserved;
};

namespace {

struct CacheEntry {
    SOUND_ASSET* asset;
    void* buffer;
};

constexpr int kCacheSlots = 100;
constexpr int kVoiceSlots = audio::voice_count;

SOUND_ASSET* initialised_assets_storage{};
inline auto& initialised_assets() noexcept { return initialised_assets_storage; }
std::uint8_t digital_on_storage{};
inline auto& digital_on() noexcept { return digital_on_storage; }
std::uint8_t initialised_storage{};
inline auto& initialised() noexcept { return initialised_storage; }
std::uint32_t min_cd_track_storage{};
inline auto& min_cd_track() noexcept { return min_cd_track_storage; }
std::int32_t next_effect_id_storage{};
inline auto& next_effect_id() noexcept { return next_effect_id_storage; }
const std::int32_t* alternate_class_storage{};
inline auto& alternate_class() noexcept { return alternate_class_storage; }
std::uint32_t cd_track_storage{};
inline auto& cd_track() noexcept { return cd_track_storage; }
std::int32_t cd_enabled_storage{};
inline auto& cd_enabled() noexcept { return cd_enabled_storage; }
std::int32_t voice_count_storage{};
inline auto& voice_count() noexcept { return voice_count_storage; }
char driver_description_storage[256]{};
inline auto& driver_description() noexcept { return driver_description_storage; }
std::int32_t cache_count_storage{};
inline auto& cache_count() noexcept { return cache_count_storage; }
const std::int32_t* primary_class_storage{};
inline auto& primary_class() noexcept { return primary_class_storage; }
std::int32_t cache_bytes_storage{};
inline auto& cache_bytes() noexcept { return cache_bytes_storage; }
inline auto& max_cache_bytes() noexcept { return campaign_sound_state.maximum_cache_bytes; }
CacheEntry cache_storage[kCacheSlots]{};
inline auto& cache() noexcept { return cache_storage; }
SoundVoice voices_storage[kVoiceSlots]{};
inline auto& voices() noexcept { return voices_storage; }
std::int32_t new_assets_storage{};
inline auto& new_assets() noexcept { return new_assets_storage; }
std::int32_t reused_assets_storage{};
inline auto& reused_assets() noexcept { return reused_assets_storage; }
std::int32_t first_uses_storage{};
inline auto& first_uses() noexcept { return first_uses_storage; }
std::int32_t cache_hits_storage{};
inline auto& cache_hits() noexcept { return cache_hits_storage; }
std::int32_t cache_misses_storage{};
inline auto& cache_misses() noexcept { return cache_misses_storage; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline int& error_line() noexcept { return ::dk::g_error_line; }
inline const char*& trace_file() noexcept { return ::dk::g_trace_file; }
inline int& trace_line() noexcept { return ::dk::g_trace_line; }

constexpr std::int32_t signed_word(std::uint32_t value) {
    return std::bit_cast<std::int32_t>(value);
}

constexpr std::int32_t add(std::int32_t a, std::int32_t b) {
    return signed_word(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}

constexpr std::int32_t subtract(std::int32_t a, std::int32_t b) {
    return signed_word(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b));
}

constexpr std::int32_t clamp_level(std::int32_t value) {
    return std::clamp(value, 0, 127);
}


void assert_sound(bool condition, int line, const char* file, const char* expression) {
    if (!condition) ::dk::Debug_Assert(
        line, file, expression);
}

template<class... Args>
void trace(int level, int line, const char* file, const char* format, Args... args) {
    trace_file() = file;
    trace_line() = line;
    ::dk::tlog(level, format, args...);
}

template<class... Args>
void log(int level, int line, const char* file, const char* format, Args... args) {
    trace(level, line, file, format, args...);
}

void error(int level, int line, const char* file, const char* message) {
    error_file() = file;
    error_line() = line;
    ::dk::_error(level, message);
}

void clear_initialised_effects() {
    for (int i = 0; i < cache_count(); ++i) {
        auto& entry = cache()[i];
        const auto bytes = entry.asset->bytes;
        if (cache_bytes() < bytes) {
            log(1, 0xE0, original_data::str_005D1890, original_data::str_005D18B4, cache_bytes(), bytes);
            cache_bytes() = 0;
        } else {
            cache_bytes() = subtract(cache_bytes(), bytes);
        }
        dk_free(&entry.buffer);
    }
    cache_count() = 0;
    while (auto* asset = initialised_assets()) {
        initialised_assets() = asset->next;
        dk_free(reinterpret_cast<void**>(&asset->name));
        dk_free(reinterpret_cast<void**>(&asset));
    }
    new_assets() = 0;
    reused_assets() = 0;
    next_effect_id() = 0;
}

bool asset_in_use(const SOUND_ASSET* asset) {
    for (int i = 0; i < voice_count(); ++i) {
        const auto& voice = voices()[i];
        if (voice.asset == asset && audio::voice_playing(voice.channel)) return true;
    }
    return false;
}

bool evict_cache_entry() {
    // An empty cache is a successful no-op in the native eviction loop.
    if (cache_count() == 0) return true;
    int selected = 0;
    bool found = false;
    for (int i = 0; i < cache_count(); ++i) {
        auto* const candidate = cache()[i].asset;
        // Slot zero is the initial use-count baseline even when it is still playing.
        if (cache()[selected].asset->uses >= candidate->uses && !asset_in_use(candidate)) {
            selected = i;
            found = true;
        }
    }
    if (!found) return false;

    auto& entry = cache()[selected];
    cache_bytes() = subtract(cache_bytes(), entry.asset->bytes);
    assert_sound(cache_bytes() >= 0, 0x145, original_data::str_005D18DC, original_data::str_005D18CC);
    dk_free(&entry.buffer);
    if (cache_count() > 1 && selected < cache_count() - 1) entry = cache()[cache_count() - 1];
    cache_count() = add(cache_count(), -1);
    return true;
}

int get_free_voice(std::int32_t priority) {
    for (int i = 0; i < voice_count(); ++i) {
        auto& voice = voices()[i];
        if (!voice.reserved && !audio::voice_playing(voice.channel)) return i;
    }
    for (int i = 0; i < voice_count(); ++i) {
        auto& voice = voices()[i];
        if (!voice.reserved && voice.priority != -1 && (priority == -1 || voice.priority < priority)) {
            audio::stop_voice(voice.channel);
            return i;
        }
    }
    return -1;
}

std::int32_t start_cache_effect(std::int32_t slot, SoundVoice* voice, std::int32_t volume,
    std::int32_t owner, std::int32_t priority, std::int32_t id, std::int32_t loops, std::int32_t pan,
    audio::Category category) {
    assert_sound(slot >= 0, 0x326, original_data::str_005D1BF0, original_data::str_005D1BE0);
    assert_sound(slot < kCacheSlots, 0x327, original_data::str_005D1C34, original_data::str_005D1C14);
    auto* asset = cache()[slot].asset;
    const auto now = audio::milliseconds();
    const auto volume_word = static_cast<std::uint32_t>(volume);
    if (now - asset->last_play_ms <= 200 && volume_word - asset->last_volume < 32) return 0;
    asset->last_play_ms = now;
    asset->last_volume = volume_word;
    if (!audio::start_voice(voice->channel, cache()[slot].buffer,
                            static_cast<std::size_t>(asset->bytes), loops, volume, pan, category)) {
        log(2, 0x344, original_data::str_005D1C58, original_data::str_005D1C7C, asset->name);
        asset->failed = 1;
        return 0;
    }
    voice->asset = asset;
    voice->owner = owner;
    voice->priority = priority;
    voice->effect_id = id;
    return 1;
}

std::int32_t play_sound_effect(const SOUND_EFFECT* effect, std::int32_t owner,
    std::int32_t volume, std::int32_t priority, std::int32_t pan, audio::Category category) {
    assert_sound(effect != nullptr, 0x3BB, original_data::str_005D1CA8, original_data::str_005D1CA4);
    if (!digital_on() || !effect->asset) return 1;
    if (owner < -1) {
        log(2, 0x1E0, original_data::str_005D1A58, original_data::str_005D1A7C, owner);
    } else if (owner != -1) {
        for (int i = 0; i < voice_count(); ++i) {
            auto& voice = voices()[i];
            if (audio::voice_playing(voice.channel) && voice.owner == owner) {
                audio::stop_voice(voice.channel);
            }
        }
    }
    const auto voice = get_free_voice(priority);
    if (voice == -1) return 0;
    const auto slot = Sound_HitCache(effect->asset);
    if (slot == -1) return 0;
    return start_cache_effect(slot, &voices()[voice], clamp_level(volume == -1 ? effect->volume : volume),
        owner, priority, effect->id, effect->loops, clamp_level(pan), category);
}

} // namespace

void Sound_ClearInitialisedEffects() {
    clear_initialised_effects();
}

void Sound_InitEffect(SOUND_EFFECT* effect, const char* name, std::int32_t volume) {
    assert_sound(effect != nullptr, 0x26E, original_data::str_005D1B90, original_data::str_005D1B8C);
    effect->id = next_effect_id();
    next_effect_id() = add(next_effect_id(), 1);
    effect->loops = 1;
    effect->volume = clamp_level(volume);
    if (!*name) {
        log(2, 0x20C, original_data::str_005D1A94, original_data::str_005D1AB8);
        effect->asset = nullptr;
        return;
    }

    for (auto* asset = initialised_assets(); asset; asset = asset->next) {
        if (!::_stricmp(name, asset->name)) {
            reused_assets() = add(reused_assets(), 1);
            effect->asset = asset;
            return;
        }
    }
    auto* asset = static_cast<SOUND_ASSET*>(dk_malloc(sizeof(SOUND_ASSET)));
    if (!asset) error(3, 0x21E, original_data::str_005D1AD0, original_data::str_005D1AF4);
    new_assets() = add(new_assets(), 1);
    asset->uses = 0;
    asset->bytes = -1;
    asset->last_play_ms = 0;
    asset->last_volume = 0;
    asset->name = dk_strdup(name);
    asset->failed = 1;
    asset->next = initialised_assets();
    const auto* alternate = alternate_class();
    initialised_assets() = asset;
    if ((alternate && PackMan_FastFindInClass(name, alternate, &asset->file)) ||
        (primary_class() && PackMan_FastFindInClass(name, primary_class(), &asset->file))) {
        asset->bytes = signed_word(asset->file.size);
    }
    if (asset->bytes == -1) {
        log(2, 0x246, original_data::str_005D1B00, original_data::str_005D1B24, name);
    } else if (max_cache_bytes() < asset->bytes) {
        log(2, 0x252, original_data::str_005D1B38, original_data::str_005D1B5C, name, max_cache_bytes() / 1024);
    } else {
        asset->failed = 0;
    }
    effect->asset = asset;
}

void Sound_ClearEffect(SOUND_EFFECT* effect) {
    effect->asset = nullptr;
    effect->id = -1;
    effect->loops = -1;
    effect->volume = -1;
}

void Sound_SetEffectLooping(SOUND_EFFECT* effect, std::int32_t loops) {
    assert_sound(loops >= 0, 0x2A4, original_data::str_005D1BBC, original_data::str_005D1BB4);
    effect->loops = loops;
}

bool Sound_StopEffect(const SOUND_EFFECT* effect) {
    bool stopped = false;
    for (int i = 0; i < voice_count(); ++i) {
        auto& voice = voices()[i];
        if (audio::voice_playing(voice.channel) && voice.effect_id == effect->id) {
            audio::stop_voice(voice.channel);
            stopped = true;
        }
    }
    return stopped;
}

bool Sound_StopAllVoices() {
    bool stopped = false;
    for (int i = 0; i < voice_count(); ++i) {
        auto& voice = voices()[i];
        if (audio::voice_playing(voice.channel)) {
            stopped = true;
            audio::stop_voice(voice.channel);
        }
    }
    return stopped;
}

bool Sound_IsClearedEffect(const SOUND_EFFECT* effect) {
    return !effect->asset;
}

std::int32_t Sound_StartCacheEffect(std::int32_t slot, SoundVoice* voice, std::int32_t volume,
    std::int32_t owner, std::int32_t priority, std::int32_t id, std::int32_t loops, std::int32_t pan) {
    return start_cache_effect(slot, voice, volume, owner, priority, id, loops, pan, audio::Category::sfx);
}

std::int32_t Sound_GetFreeVoice(std::int32_t priority) {
    return get_free_voice(priority);
}

std::int32_t Sound_PlaySoundEffect(const SOUND_EFFECT* effect, std::int32_t owner,
    std::int32_t volume, std::int32_t priority, std::int32_t pan) {
    return play_sound_effect(effect, owner, volume, priority, pan, audio::Category::sfx);
}

std::int32_t Sound_HitCache(SOUND_ASSET* asset) {
    assert_sound(cache_count() <= kCacheSlots, 0x16F, original_data::str_005D1920, original_data::str_005D1900);
    if (max_cache_bytes() < cache_bytes()) {
        log(2, 0x172, original_data::str_005D1944, original_data::str_005D1968, cache_bytes(), max_cache_bytes());
        return -1;
    }
    if (asset->failed) return -1;
    if (asset->uses == 0) first_uses() = add(first_uses(), 1);
    ++asset->uses;
    for (int i = 0; i < cache_count(); ++i) {
        if (cache()[i].asset == asset) {
            cache_hits() = add(cache_hits(), 1);
            return i;
        }
    }
    cache_misses() = add(cache_misses(), 1);
    while (subtract(max_cache_bytes(), cache_bytes()) < asset->bytes || cache_count() == kCacheSlots) {
        if (!evict_cache_entry()) return -1;
    }
    assert_sound(subtract(max_cache_bytes(), cache_bytes()) >= asset->bytes, 0x19C, original_data::str_005D19A8, original_data::str_005D1988);
    assert_sound(cache_count() < kCacheSlots, 0x19D, original_data::str_005D19EC, original_data::str_005D19CC);
    auto& entry = cache()[cache_count()];
    entry.buffer = dk_malloc(static_cast<std::uint32_t>(asset->bytes));
    if (!entry.buffer) return -1;
    if (!PackMan_FastRead(entry.buffer, &asset->file)) {
        dk_free(&entry.buffer);
        asset->failed = 1;
        log(2, 0x1AF, original_data::str_005D1A10, original_data::str_005D1A34, asset->name);
        return -1;
    }
    entry.asset = asset;
    cache_bytes() = add(cache_bytes(), asset->bytes);
    const auto slot = cache_count();
    cache_count() = add(slot, 1);
    return slot;
}

std::int32_t Sound_Effect(const SOUND_EFFECT* effect, std::int32_t owner) {
    assert_sound(effect != nullptr, 0x405, original_data::str_005D1CD0, original_data::str_005D1CCC);
    return Sound_PlaySoundEffect(effect, owner, effect->volume, -1, 64);
}

std::int32_t Sound_VoiceEffect(const SOUND_EFFECT* effect, std::int32_t owner) {
    assert_sound(effect != nullptr, 0x405, original_data::str_005D1CD0, original_data::str_005D1CCC);
    return play_sound_effect(effect, owner, effect->volume, -1, 64, audio::Category::voice);
}

std::int32_t Sound_MusicEffect(const SOUND_EFFECT* effect, std::int32_t owner) {
    assert_sound(effect != nullptr, 0x405, original_data::str_005D1CD0, original_data::str_005D1CCC);
    return play_sound_effect(effect, owner, effect->volume, -1, 64, audio::Category::music);
}

std::int32_t Sound_GetReserved(RESERVED_VOICE* reserved) {
    assert_sound(reserved != nullptr, 0x426, original_data::str_005D1CF8, original_data::str_005D1CF4);
    *reserved = {-1, 0, nullptr, nullptr};
    if (!digital_on()) return 1;
    for (int i = add(voice_count(), -1); i >= 0; --i) {
        if (!voices()[i].reserved) {
            voices()[i].reserved = 1;
            reserved->index = i;
            return 1;
        }
    }
    return 0;
}

void Sound_ReleaseReserved(RESERVED_VOICE* reserved) {
    assert_sound(reserved != nullptr, 0x451, original_data::str_005D1D20, original_data::str_005D1D1C);
    if (reserved->index != -1) {
        voices()[reserved->index].reserved = 0;
        reserved->index = -1;
    }
    while (auto* node = reserved->head) {
        reserved->head = node->next;
        dk_free(reinterpret_cast<void**>(&node));
    }
    // Unlike UpdateReserved, release does not decrement the queue count.
    reserved->tail = nullptr;
}

std::int32_t Sound_PlayReserved(const RESERVED_VOICE* reserved, const SOUND_EFFECT* effect) {
    if (!digital_on() || !reserved || !effect || reserved->index == -1 || !effect->asset) return 0;
    if (audio::voice_playing(voices()[reserved->index].channel)) return 0;
    const auto slot = Sound_HitCache(effect->asset);
    if (slot == -1) return 0;
    return start_cache_effect(slot, &voices()[reserved->index], effect->volume, -1, -1,
        effect->id, effect->loops, 64, audio::Category::voice);
}

std::int32_t Sound_QueueReserved(RESERVED_VOICE* reserved, const SOUND_EFFECT* effect) {
    if (!digital_on()) return 0;
    assert_sound(reserved != nullptr, 0x4C7, original_data::str_005D1D48, original_data::str_005D1D44);
    assert_sound(effect != nullptr, 0x4C8, original_data::str_005D1D70, original_data::str_005D1D6C);
    if (reserved->index == -1 || !effect->asset) return 0;
    auto* node = static_cast<SOUND_EFFECT_NODE*>(dk_malloc(sizeof(SOUND_EFFECT_NODE)));
    if (!node) error(3, 0x4DB, original_data::str_005D1D94, original_data::str_005D1DB8);
    *node = {*effect, nullptr};
    if (!reserved->head) {
        reserved->tail = node;
        reserved->head = node;
    } else {
        reserved->tail->next = node;
        reserved->tail = node;
    }
    reserved->queued = add(reserved->queued, 1);
    return 1;
}

std::int32_t Sound_UpdateReserved(RESERVED_VOICE* reserved) {
    if (!digital_on() || !reserved || !reserved->head || reserved->index == -1) return 0;
    if (audio::voice_playing(voices()[reserved->index].channel)) return 0;
    auto* node = reserved->head;
    const auto slot = Sound_HitCache(node->effect.asset);
    if (slot == -1) return 0;
    const auto& effect = node->effect;
    const auto started = start_cache_effect(slot, &voices()[reserved->index], effect.volume, -1, -1,
        effect.id, effect.loops, 64, audio::Category::voice);
    reserved->head = node->next;
    if (!reserved->head) reserved->tail = nullptr;
    dk_free(reinterpret_cast<void**>(&node));
    reserved->queued = add(reserved->queued, -1);
    return started;
}

void Sound_SetDigitalVolume(std::int32_t volume) {
    if (digital_on()) audio::set_effects_volume(volume);
}

std::int32_t Sound_GetDigitalVolume() {
    return digital_on() ? audio::effects_volume() : 0;
}

void Sound_SetVoiceVolume(std::int32_t volume) {
    if (digital_on()) audio::set_voice_volume(volume);
}

std::int32_t Sound_GetVoiceVolume() {
    return digital_on() ? audio::voice_volume() : 0;
}

SoundDriver* Sound_GetDriver() {
    // The mixer does not expose a compatible driver handle.
    return nullptr;
}

std::uint32_t Sound_CdTrack() {
    return cd_track();
}

std::uint32_t Sound_GetCDTrackCount() {
    return cd_enabled() ? audio::last_track() : 0U;
}

void Sound_SetCdVolume(std::int32_t volume) {
    if (cd_enabled()) audio::set_music_volume(volume);
}

std::int32_t Sound_GetCdVolume() {
    return Sound_RedbookOn() ? audio::music_volume() : 0;
}

void Sound_SetMinCDTrack(std::uint32_t track) {
    min_cd_track() = (std::max)(1U, track);
}

std::uint32_t Sound_PlayCD(std::uint32_t track) {
    if (!Sound_RedbookOn()) return 0;
    if (track > audio::last_track() || track < min_cd_track())
        track = audio::next_track(0, min_cd_track());
    if (audio::start_music(track)) cd_track() = track;
    return cd_track();
}

void Sound_StopCD() {
    audio::stop_music();
    cd_track() = 0;
}

void Sound_CheckCD() {
    if (!cd_track() || audio::music_playing()) return;
    const auto next = audio::next_track(cd_track(), min_cd_track());
    if (next && audio::start_music(next)) cd_track() = next;
    else Sound_StopCD();
}

std::int32_t Sound_CheckCDIdentification() {
    ::dk::CD_GetCDDrives();
    const auto check = &::dk::CD_SelectVolume;
    check(original_data::str_005D1F34);
    // The pinned image jumps unconditionally over the first check's success return.
    return check(original_data::str_005D1F3C);
}

void Sound_SetMaxCache(std::int32_t bytes) {
    max_cache_bytes() = (std::max)(0, bytes);
}

void Sound_ClearSfxKnowledge() {
    log(16, 0x6F5, original_data::str_005D1F48, original_data::str_005D1F6C);
    if (add(cache_hits(), cache_misses()) > 2000) {
        log(16, 0x6FA, original_data::str_005D1F84, original_data::str_005D1FA8);
        log(16, 0x6FB, original_data::str_005D1FAC, original_data::str_005D1FD0);
        log(16, 0x6FC, original_data::str_005D1FE0, original_data::str_005D2004);
        log(16, 0x6FD, original_data::str_005D2008, original_data::str_005D202C, add(new_assets(), reused_assets()));
        log(16, 0x6FE, original_data::str_005D204C, original_data::str_005D2070, new_assets(), reused_assets());
        log(16, 0x6FF, original_data::str_005D2098, original_data::str_005D20BC);
        log(16, 0x700, original_data::str_005D20C0, original_data::str_005D20E4, first_uses());
        log(16, 0x701, original_data::str_005D2104, original_data::str_005D2128, add(cache_hits(), cache_misses()));
        log(16, 0x702, original_data::str_005D2148, original_data::str_005D216C, cache_misses());
        log(16, 0x703, original_data::str_005D218C, original_data::str_005D21B0);
        log(16, 0x704, original_data::str_005D21B4, original_data::str_005D21D8, add(subtract(cache_hits(), first_uses()), cache_misses()));
        log(16, 0x705, original_data::str_005D21F8, original_data::str_005D221C, subtract(cache_misses(), first_uses()), cache_hits());
        log(16, 0x706, original_data::str_005D2244, original_data::str_005D2268);
    }
    clear_initialised_effects();
    cache_misses() = 0;
    cache_hits() = 0;
    first_uses() = 0;
}

void Sound_SetPackClass(const std::int32_t* primary, const std::int32_t* alternate) {
    if (!initialised()) error(4, 0x720, original_data::str_005D226C, original_data::str_005D2290);
    assert_sound(primary != nullptr, 0x723, original_data::str_005D22C0, original_data::str_005D22AC);
    assert_sound(alternate != nullptr, 0x724, original_data::str_005D22F8, original_data::str_005D22E4);
    primary_class() = primary;
    alternate_class() = alternate;
}

std::uint8_t Sound_DigitalOn() {
    return digital_on();
}

bool Sound_RedbookOn() {
    return Sound_GetCDTrackCount() != 0;
}

char* Sound_DriverString() {
    return driver_description();
}

std::int32_t Sound_WaveOutOpen(SoundDriver** output, std::uint32_t, std::int16_t, std::int16_t) {
    if (output) *output = nullptr;
    return -1;
}

std::int32_t Sound_Init(std::int32_t digital, std::int32_t cd) {
    if (initialised() == 1) return 0;
    std::memcpy(driver_description(), original_data::str_005D231C, 16);
    digital_on() = 0;
    initialised() = 1;
    cd_track() = 0;
    primary_class() = nullptr;
    alternate_class() = nullptr;
    cd_enabled() = cd;
    voice_count() = 0;
    cache_bytes() = 0;
    next_effect_id() = 0;
    cache_count() = 0;
    cache_misses() = 0;
    cache_hits() = 0;
    min_cd_track() = 1;
    first_uses() = 0;
    max_cache_bytes() = 0x40000;

    clear_initialised_effects();
    if (digital || cd) {
        if (audio::open(cd != 0)) {
            standalone_startup_stage("SDL3_mixer audio device opened");
            if (digital) {
                digital_on() = 1;
                voice_count() = kVoiceSlots;
                for (int i = 0; i < kVoiceSlots; ++i)
                    voices()[i] = {i, nullptr, -1, -1, -1, 0};
            }
            if (const auto* name = audio::driver_name())
                strcpy_s(driver_description(), 256, name);
        } else {
            trace(2, 0x7EF, original_data::str_005D245C, "%s", audio::last_error());
        }
    }
    return 1;
}

void Sound_Close() {
    if (!initialised()) return;
    initialised() = 0;
    audio::close();
    Sound_ClearSfxKnowledge();
    cd_track() = 0;
    cd_enabled() = 0;
    voice_count() = 0;
    digital_on() = 0;
}

} // namespace dk
