#include "audio_backend.h"
#ifdef DARKREIGN_RUNTIME_DATA
#include "dk_platform_posix.h"
#endif

#include <SDL3/SDL.h>
#include <SDL3_mixer/SDL_mixer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <system_error>

// SDL3_mixer backend. Each engine voice owns one MIX_Track and the decoded
// MIX_Audio it plays; music and movie PCM each use a dedicated track.
namespace dk::audio {
namespace {

constexpr unsigned track_slots = 100;
constexpr int max_level = 127;
constexpr std::uint64_t max_decoded_bytes = 8 * 1024 * 1024;
constexpr std::uint64_t max_conversion_bytes = 16 * 1024 * 1024;
// Movie PCM may run ahead of playback by this many output bytes (16-bit stereo
// at the device rate), the same bound as the SDL2 ring buffer it replaces.
constexpr std::uint64_t movie_capacity = 1u << 20;

struct Voice {
    MIX_Track* track{};
    MIX_Audio* audio{};
    int volume{max_level};
    Category category{Category::sfx};
};

std::filesystem::path asset_root;
std::array<Voice, voice_count> voices;
std::array<bool, track_slots> tracks;
MIX_Mixer* mixer{};
MIX_Track* music_track{};
MIX_Audio* music{};
bool audio_open{}, owns_subsystem{}, owns_mixer_library{};
int effects_level = max_level, voice_level = max_level, music_level = 64, device_rate{};
unsigned highest_track{};
char error_message[512]{};

struct MovieAudio {
    MIX_Track* track{};
    SDL_AudioStream* stream{};
    bool paused_music{};
    unsigned source_rate{}, stride{};
} movie;

bool fail(const char* message, const char* detail = "") noexcept {
    std::snprintf(error_message, sizeof(error_message), "%s%s", message, detail);
    return false;
}

int level(int value) noexcept { return std::clamp(value, 0, max_level); }
float gain(int value) noexcept { return static_cast<float>(level(value)) / static_cast<float>(max_level); }

int category_level(Category category) noexcept {
    switch (category) {
    case Category::voice: return voice_level;
    case Category::music: return music_level;
    case Category::sfx:
    default: return effects_level;
    }
}

void update_movie_gain() noexcept {
    if (audio_open && movie.track) MIX_SetTrackGain(movie.track, gain(std::max(effects_level, voice_level)));
}

void update_channel(int channel) noexcept {
    const auto& voice = voices[channel];
    if (voice.track) MIX_SetTrackGain(voice.track, gain(voice.volume) * gain(category_level(voice.category)));
}

std::filesystem::path track_path(unsigned track) {
    char name[16];
    std::snprintf(name, sizeof(name), "Track%02u.ogg", track);
#ifdef DARKREIGN_RUNTIME_DATA
    const auto path = asset_root / "music" / name;
    return posix::ResolveAssetPath(path.c_str(), false);
#else
    return asset_root / "music" / name;
#endif
}

void find_tracks() {
    for (unsigned n = 1; n < track_slots; ++n) {
        std::error_code error;
        if (std::filesystem::is_regular_file(track_path(n), error)) {
            tracks[n] = true;
            highest_track = n;
        }
    }
}

unsigned read16(const unsigned char* p) noexcept {
    return p[0] | static_cast<unsigned>(p[1]) << 8;
}

std::uint32_t read32(const unsigned char* p) noexcept {
    return read16(p) | static_cast<std::uint32_t>(read16(p + 2)) << 16;
}

// Validated PCM payload of a stock RIFF WAVE. Many stock effects carry LIST or
// cue chunks after their samples; SDL3_mixer rejects a RIFF cut short there, so
// the samples are handed over raw with the format read here.
struct WavePcm {
    const unsigned char* data{};
    std::size_t bytes{};
    SDL_AudioSpec spec{};
};

bool parse_wave(const void* source, std::size_t size, WavePcm& pcm) noexcept {
    if (!source || size < 12 || size > max_wave_bytes) return false;
    const auto* bytes = static_cast<const unsigned char*>(source);
    if (std::memcmp(bytes, "RIFF", 4) || std::memcmp(bytes + 8, "WAVE", 4)) return false;
    const std::uint64_t end = std::uint64_t{read32(bytes + 4)} + 8;
    if (end < 12 || (end != size &&
        !((end & 1) && end + 1 == size && bytes[size - 1] == 0))) return false;

    unsigned stride = 0, rate = 0, channels = 0, bits = 0;
    for (std::size_t pos = 12; end - pos >= 8;) {
        const auto* chunk = bytes + pos;
        const auto count = read32(chunk + 4);
        pos += 8;
        if (count > end - pos) return false;
        if (!std::memcmp(chunk, "fmt ", 4)) {
            if (stride || count < 16 || read16(bytes + pos) != 1) return false;
            channels = read16(bytes + pos + 2);
            bits = read16(bytes + pos + 14);
            rate = read32(bytes + pos + 4);
            stride = read16(bytes + pos + 12);
            if ((channels != 1 && channels != 2) || (bits != 8 && bits != 16) ||
                rate < 8000 || rate > 48000 || stride != channels * bits / 8 ||
                read32(bytes + pos + 8) != rate * stride) return false;
        } else if (!std::memcmp(chunk, "data", 4)) {
            if (!stride || !count || count % stride) return false;
            const auto samples = std::uint64_t{count / stride};
            const auto output = (samples * static_cast<unsigned>(device_rate) + rate - 1) / rate;
            // Limit the worst-case conversion to the mixer rate, not only the
            // final sample count.
            const auto worst = samples * (static_cast<unsigned>(device_rate) / rate + 2);
            if (4 * output > max_decoded_bytes || 8 * worst > max_conversion_bytes) return false;
            // Ignore stock bytes beyond the first bounded PCM payload rather
            // than interpreting them as a second RIFF chunk.
            pcm.data = bytes + pos;
            pcm.bytes = count;
            pcm.spec = {bits == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE, static_cast<int>(channels),
                        static_cast<int>(rate)};
            return true;
        }
        pos += count;
        if (count & 1) {
            if (pos == end) return false;
            ++pos;
        }
    }
    return false;
}

// Plays `track` from the start. loops: -1 repeats forever, 0 plays once.
bool play_track(MIX_Track* track, int loops, bool halt_when_exhausted = true) {
    const auto options = SDL_CreateProperties();
    if (!options) return false;
    SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, loops);
    SDL_SetBooleanProperty(options, MIX_PROP_PLAY_HALT_WHEN_EXHAUSTED_BOOLEAN, halt_when_exhausted);
    const bool played = MIX_PlayTrack(track, options);
    SDL_DestroyProperties(options);
    return played;
}

// Input bytes the movie stream may hold before the queue counts as full.
std::uint64_t movie_input_limit() noexcept {
    const auto frames = movie_capacity / 4;
    return frames * movie.source_rate / static_cast<unsigned>(device_rate) * movie.stride;
}

} // namespace

void set_asset_root(const std::filesystem::path& root) { asset_root = root; }

bool open(bool enable_music) {
    if (audio_open) return fail("Game audio is already open");
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return fail("SDL audio initialization: ", SDL_GetError());
    owns_subsystem = true;
    if (!MIX_Init()) {
        fail("SDL_mixer initialization: ", SDL_GetError());
        close();
        return false;
    }
    owns_mixer_library = true;
    if (enable_music) find_tracks();

    const SDL_AudioSpec request{SDL_AUDIO_S16, 2, 44100};
    mixer = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &request);
    if (!mixer) {
        fail("SDL_mixer open device: ", SDL_GetError());
        close();
        return false;
    }
    audio_open = true;
    SDL_AudioSpec spec{};
    if (!MIX_GetMixerFormat(mixer, &spec) || spec.freq < 8000 || spec.freq > 192000) {
        fail("SDL_mixer could not report a usable output rate");
        close();
        return false;
    }
    device_rate = spec.freq;
    for (auto& voice : voices) {
        voice.track = MIX_CreateTrack(mixer);
        if (!voice.track) {
            fail("SDL_mixer create voice: ", SDL_GetError());
            close();
            return false;
        }
    }
    music_track = MIX_CreateTrack(mixer);
    movie.track = MIX_CreateTrack(mixer);
    if (!music_track || !movie.track) {
        fail("SDL_mixer create music or movie track: ", SDL_GetError());
        close();
        return false;
    }
    effects_level = max_level;
    voice_level = max_level;
    set_music_volume(64);
    return true;
}

void close() noexcept {
    if (audio_open) {
        end_movie_audio();
        for (int i = 0; i < voice_count; ++i) stop_voice(i);
        stop_music();
    }
    // Destroying the mixer also destroys every track created on it.
    if (mixer) MIX_DestroyMixer(mixer);
    mixer = nullptr;
    for (auto& voice : voices) voice = {};
    music_track = nullptr;
    movie.track = nullptr;
    audio_open = false;
    if (owns_mixer_library) {
        MIX_Quit();
        owns_mixer_library = false;
    }
    if (owns_subsystem) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        owns_subsystem = false;
    }
    tracks.fill(false);
    highest_track = 0;
    device_rate = 0;
}

const char* last_error() noexcept { return error_message; }
const char* driver_name() noexcept { return audio_open ? SDL_GetCurrentAudioDriver() : nullptr; }
std::uint32_t milliseconds() noexcept { return static_cast<std::uint32_t>(SDL_GetTicks()); }

bool start_voice(int channel, const void* wav, std::size_t size, int plays, int volume, int pan, Category category) {
    if (!audio_open || channel < 0 || channel >= voice_count || plays < 0)
        return fail("Invalid game audio voice or loop count");
    WavePcm pcm;
    if (!parse_wave(wav, size, pcm)) return fail("Invalid, unsupported or oversized PCM WAVE");
    // The mixer copies the samples; the engine may reuse its cache buffer.
    auto* audio = MIX_LoadRawAudio(mixer, pcm.data, pcm.bytes, &pcm.spec);
    if (!audio) return fail("SDL_mixer load PCM: ", SDL_GetError());
    SDL_AudioSpec format{};
    const auto frames = MIX_GetAudioDuration(audio);
    if (!MIX_GetAudioFormat(audio, &format) || frames <= 0 ||
        static_cast<std::uint64_t>(frames) * SDL_AUDIO_FRAMESIZE(format) > max_decoded_bytes) {
        MIX_DestroyAudio(audio);
        return fail("SDL_mixer decoded PCM outside bounds");
    }
    stop_voice(channel);
    auto& voice = voices[channel];
    voice.audio = audio;
    voice.volume = level(volume);
    voice.category = category;
    update_channel(channel);
    const int p = level(pan);
    // Equal-power stereo panning with natural cross-bleed (max ~88% / 12%) for headphones.
    const float norm = p <= 64 ? static_cast<float>(p - 64) / 64.0f
                               : static_cast<float>(p - 64) / 63.0f;
    const float angle = (0.5f + 0.38f * norm) * 1.5707963267948966f;
    const MIX_StereoGains gains{std::cos(angle), std::sin(angle)};
    if (!MIX_SetTrackAudio(voice.track, audio) || !MIX_SetTrackStereo(voice.track, &gains) ||
        !play_track(voice.track, plays == 0 ? -1 : plays - 1)) {
        fail("SDL_mixer start voice: ", SDL_GetError());
        stop_voice(channel);
        return false;
    }
    return true;
}

bool voice_playing(int channel) noexcept {
    if (!audio_open || channel < 0 || channel >= voice_count) return false;
    if (!voices[channel].audio) return false;
    if (MIX_TrackPlaying(voices[channel].track)) return true;
    stop_voice(channel);
    return false;
}

void stop_voice(int channel) noexcept {
    if (!audio_open || channel < 0 || channel >= voice_count || !voices[channel].audio) return;
    auto& voice = voices[channel];
    MIX_StopTrack(voice.track, 0);
    MIX_SetTrackAudio(voice.track, nullptr);
    MIX_DestroyAudio(voice.audio);
    voice.audio = nullptr;
    voice.volume = max_level;
    voice.category = Category::sfx;
}

void set_effects_volume(int value) noexcept {
    effects_level = level(value);
    if (audio_open) {
        for (int channel = 0; channel < voice_count; ++channel)
            if (voices[channel].category == Category::sfx) update_channel(channel);
        update_movie_gain();
    }
}

int effects_volume() noexcept { return effects_level; }

void set_voice_volume(int value) noexcept {
    voice_level = level(value);
    if (audio_open) {
        for (int channel = 0; channel < voice_count; ++channel)
            if (voices[channel].category == Category::voice) update_channel(channel);
        update_movie_gain();
    }
}

int voice_volume() noexcept { return voice_level; }

unsigned last_track() noexcept { return highest_track; }
bool has_track(unsigned track) noexcept { return track < tracks.size() && tracks[track]; }

unsigned next_track(unsigned current, unsigned minimum) noexcept {
    minimum = std::max(1u, minimum);
    if (minimum > highest_track) return 0;
    for (auto n = current < highest_track ? std::max(current + 1, minimum) : minimum;
         n <= highest_track; ++n) {
        if (has_track(n)) return n;
    }
    for (auto n = minimum; n <= highest_track && n <= current; ++n) {
        if (has_track(n)) return n;
    }
    return 0;
}

bool start_music(unsigned track) {
    if (!audio_open || !has_track(track)) return fail("Requested numbered Ogg track is absent");
    const auto path = track_path(track).u8string();
    auto* input = SDL_IOFromFile(reinterpret_cast<const char*>(path.c_str()), "rb");
    if (!input) return fail("SDL Ogg stream: ", SDL_GetError());
    // Stream the track from disk rather than decoding it all up front.
    auto* track_music = MIX_LoadAudio_IO(mixer, input, false, true);
    if (!track_music) return fail("SDL_mixer load Ogg: ", SDL_GetError());
    stop_music();
    if (!MIX_SetTrackAudio(music_track, track_music) || !play_track(music_track, 0)) {
        fail("SDL_mixer play Ogg: ", SDL_GetError());
        MIX_SetTrackAudio(music_track, nullptr);
        MIX_DestroyAudio(track_music);
        return false;
    }
    music = track_music;
    return true;
}

bool music_playing() noexcept { return audio_open && music && MIX_TrackPlaying(music_track); }

double music_position() noexcept {
    if (!music_playing()) return -1.0;
    const auto frames = MIX_GetTrackPlaybackPosition(music_track);
    if (frames < 0) return -1.0;
    return static_cast<double>(MIX_TrackFramesToMS(music_track, frames)) / 1000.0;
}

unsigned music_seconds_remaining() noexcept {
    const auto position = music_position();
    if (position < 0) return 0;
    const auto frames = MIX_GetAudioDuration(music);
    if (frames < 0) return 0;
    const auto remaining = static_cast<double>(MIX_AudioFramesToMS(music, frames)) / 1000.0 - position;
    return remaining > 0 && remaining < UINT32_MAX ? static_cast<unsigned>(remaining) : 0;
}

void stop_music() noexcept {
    if (!audio_open || !music) return;
    movie.paused_music = false;
    MIX_StopTrack(music_track, 0);
    MIX_SetTrackAudio(music_track, nullptr);
    MIX_DestroyAudio(music);
    music = nullptr;
}

void set_music_volume(int value) noexcept {
    music_level = level(value);
    if (audio_open) {
        MIX_SetTrackGain(music_track, gain(music_level));
        for (int channel = 0; channel < voice_count; ++channel)
            if (voices[channel].category == Category::music) update_channel(channel);
    }
}

int music_volume() noexcept { return music_level; }

bool begin_movie_audio(int rate, int channels, int bits) {
    if (!audio_open || movie.stream || rate < 1000 || rate > 192000 ||
        (channels != 1 && channels != 2) || (bits != 8 && bits != 16))
        return fail("Invalid movie PCM format or mixer ownership");
    const SDL_AudioSpec source{bits == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE, channels, rate};
    // The mixer sets the output side of the stream when it is bound to a track.
    movie.stream = SDL_CreateAudioStream(&source, &source);
    if (!movie.stream) return fail("Create movie PCM stream: ", SDL_GetError());
    movie.source_rate = static_cast<unsigned>(rate);
    movie.stride = static_cast<unsigned>(channels * bits / 8);
    update_movie_gain();
    // An empty stream must not end the track: frames arrive as the movie decodes.
    if (!MIX_SetTrackAudioStream(movie.track, movie.stream) || !play_track(movie.track, 0, false)) {
        fail("Start movie PCM track: ", SDL_GetError());
        end_movie_audio();
        return false;
    }
    if (music_playing() && !MIX_TrackPaused(music_track)) {
        MIX_PauseTrack(music_track);
        movie.paused_music = true;
    }
    return true;
}

bool queue_movie_audio(const void* pcm, std::size_t bytes) {
    if (!movie.stream || !pcm || bytes > 256 * 1024 || bytes % movie.stride)
        return fail("Invalid bounded movie PCM chunk");
    if (!bytes) return true;
    const auto queued = SDL_GetAudioStreamQueued(movie.stream);
    const auto headroom = std::uint64_t{4096} * movie.stride;
    if (queued < 0 || static_cast<std::uint64_t>(queued) + bytes + headroom > movie_input_limit())
        return fail("Movie PCM queue is full");
    if (!SDL_PutAudioStreamData(movie.stream, pcm, static_cast<int>(bytes)))
        return fail("Queue movie PCM: ", SDL_GetError());
    return true;
}

bool finish_movie_audio() {
    if (!movie.stream) return fail("No active movie PCM stream");
    if (!SDL_FlushAudioStream(movie.stream))
        return fail("Flush movie PCM: ", SDL_GetError());
    return true;
}

bool movie_audio_pending() noexcept {
    return movie.stream && (SDL_GetAudioStreamQueued(movie.stream) > 0 ||
                            SDL_GetAudioStreamAvailable(movie.stream) > 0);
}

void end_movie_audio() noexcept {
    if (!movie.stream) return;
    if (movie.track) {
        MIX_StopTrack(movie.track, 0);
        MIX_SetTrackAudioStream(movie.track, nullptr);
    }
    SDL_DestroyAudioStream(movie.stream);
    movie.stream = nullptr;
    if (movie.paused_music && music && MIX_TrackPaused(music_track)) MIX_ResumeTrack(music_track);
    movie.paused_music = false;
}

bool any_voice_playing() noexcept {
    if (!audio_open) return false;
    for (const auto& voice : voices)
        if (voice.audio && MIX_TrackPlaying(voice.track)) return true;
    return false;
}

namespace {
OutputObserver output_observer{};
void* output_observer_context{};

void SDLCALL observe_output(void*, MIX_Mixer*, const SDL_AudioSpec* spec, float* pcm, int samples) {
    if (output_observer) output_observer(output_observer_context, pcm, samples, spec->channels);
}
} // namespace

bool set_output_observer(OutputObserver observer, void* context) noexcept {
    if (!audio_open) return false;
    output_observer = observer;
    output_observer_context = context;
    return MIX_SetPostMixCallback(mixer, observer ? observe_output : nullptr, nullptr);
}

} // namespace dk::audio
