#include "shell_redsmk.h"
#include "adv_mp4.h"
#include "dk_globals.h"

#include "audio_backend.h"
#include "backbuf.h"
#include "dk_structs.h"
#include "event.h"
#include "graph.h"
#include "key.h"
#include "mouse.h"
#include "movie_backend.h"
#include "movie_timing.h"
#include "shell_redwin.h"
#include "tactics.h"
#include "tlog.h"
#include "video.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <memory>
#include <string>

namespace dk {
namespace {

constexpr auto anim_class = 0x414E494DU;
constexpr int screen_width = 640;
constexpr int screen_height = 480;

std::unique_ptr<movie::Movie> open_movie(const char* filename, bool sound) {
    std::FILE* file{};
    if (!filename || fopen_s(&file, filename, "rb") != 0) return {};
    auto movie = std::make_unique<movie::Movie>();
    if (movie->open(file, sound)) return movie;
    tlog(2, "Could not decode movie %s: %s", filename, movie->error().c_str());
    return {};
}

void centered(movie::Movie& movie, void* pixels, int width, int height, int pitch,
              int x, int y, int scale) {
    movie::blit(movie.frame(), pixels, width, height, pitch,
                x + (width - movie.width() * scale) / 2,
                y + (height - movie.height() * movie.y_scale() * scale) / 2,
                scale, std::min(2, movie.y_scale() * scale));
}

void clear_screen() {
    Graph_ScreenClear();
    if (auto* back = Backbuf_GetBackbuffer())
        Graph_BmpFill(back, nullptr, nullptr, 0);
    Backbuf_UngetBackbuffer();
}

void reset_input() {
    Key_Acquire();
    Mouse_Acquire();
    Mouse_ResetButtons();
    Key_FlushBuffer();
    Event_ResetEvents();
    Key_Clear();
}

bool movie_interrupted() {
    return !Tactics_ProcessWinMessages() || redwinEvent();
}

void drain_skip_click() {
    constexpr auto skip_buttons = SDL_BUTTON_LMASK | SDL_BUTTON_RMASK;
    const auto held = SDL_GetMouseState(nullptr, nullptr) & skip_buttons;
    if (!held) return;

    constexpr auto release_wait_ms = 250;
    const auto start = SDL_GetTicks();
    while (Tactics_ProcessWinMessages() && (SDL_GetMouseState(nullptr, nullptr) & held) &&
           SDL_GetTicks() - start < release_wait_ms)
        SDL_Delay(1);
    // The following reset discards the queued release, or neutralizes a button
    // still held at the deadline so its eventual release is ignored.
}

class MovieAudio {
public:
    MovieAudio(const movie::Movie& movie, int speed)
        : active_(movie.rate() && audio::begin_movie_audio(movie.rate() * speed, movie.channels(), movie.bits())) {}
    ~MovieAudio() { stop(); }

    void submit(movie::Frame frame) {
        if (active_ && frame.pcm_bytes && !audio::queue_movie_audio(frame.pcm, frame.pcm_bytes))
            stop();
    }

    bool drain() {
        if (!active_ || !audio::finish_movie_audio()) return false;
        const auto start = SDL_GetTicks();
        while (SDL_GetTicks() - start < 2000 && audio::movie_audio_pending()) {
            if (movie_interrupted()) return true;
            SDL_Delay(1);
        }
        return false;
    }

private:
    void stop() {
        if (active_) audio::end_movie_audio();
        active_ = false;
    }
    bool active_;
};

int play_movie(const char* filename, int x, int y, movie::Playback playback) {
    auto movie = open_movie(filename, true);
    if (!movie) return 0;
    const bool intro = playback == movie::Playback::intro;
    const auto timing = movie::playback_timing(filename, std::chrono::microseconds(movie->frame_us()), playback);
    const bool adjusted = timing.speed != 1 || timing.paced;
    const int previous_cursor = Mouse_Vis(0);
    struct RestoreCursor {
        int visibility;
        ~RestoreCursor() { Mouse_Vis(visibility); }
    } restore_cursor{previous_cursor};

    const bool doubled = intro && Video_UsesFullscreenMovieMode() && movie->width() == 320 &&
                         movie->height() == 240 && movie->y_scale() == 1 &&
                         !reinterpret_cast<const std::uint8_t&>(::dk::tactics_run_options.skip_movies);
    if (intro) clear_screen();
    if (doubled || adjusted) reset_input();
    PALETTEENTRY colors[256];
    bool interrupted = false;
    {
        MovieAudio sound(*movie, timing.speed);
        using Clock = std::chrono::steady_clock;
        auto deadline = Clock::now();
        for (;;) {
            auto* back = Backbuf_GetBackbuffer();
            if (!back) break;
            const auto frame = movie->frame();
            for (int i = 0; i < 256; ++i) {
                const auto* rgb = frame.palette + i * 3;
                colors[i] = {rgb[0], rgb[1], rgb[2], 0};
            }
            if (!adjusted) Video_SetPalette(colors, 0, 256);
            centered(*movie, back->pixels, std::min(back->width, screen_width),
                     std::min(back->height, screen_height), back->width, x, y, doubled ? 2 : 1);
            Backbuf_UngetBackbuffer();
            sound.submit(frame);
            const auto presenting = Clock::now();
            // Present without advancing the menu fade, which can overwrite the movie palette.
            if (adjusted) {
                if (Video_BlitOffScreen() || Video_FlipMovieFrame(colors)) break;
            } else {
                Graph_PageUpdate();
            }

            deadline = timing.next_deadline(deadline, presenting);
            while (!(interrupted = movie_interrupted()) && Clock::now() < deadline)
                SDL_Delay(1);
            if (interrupted) break;
            const auto next = movie->advance();
            if (next == movie::Movie::Step::end) interrupted = sound.drain();
            if (next == movie::Movie::Step::error)
                tlog(2, "Could not continue movie %s: %s", filename, movie->error().c_str());
            if (next != movie::Movie::Step::frame) break;
        }
    }
    if (intro) clear_screen();
    if (interrupted) drain_skip_click();
    reset_input();
    return 1;
}

} // namespace

void radfree(void* memory) {
    dk_free(&memory);
}

std::intptr_t redsmkProcANIM(REDWIN_WINDOW* window, unsigned message, RedSmkWord a, RedSmkWord b, RedSmkWord c, RedSmkWord d) {
    const auto draw_frame = [window] {
        const auto frame = window->movie->frame();
        if (window->owned) {
            movie::blit(frame, window->owned, window->width, window->height, window->width,
                        0, 0, 1, window->movie->y_scale());
        } else {
            movie::blit(frame, window->movie_output, window->draw_width, window->draw_height,
                        window->draw_width, window->x, window->y, 1, window->movie->y_scale());
        }
    };
    switch (static_cast<std::uint16_t>(message)) {
        case 1: {
            auto movie = open_movie(reinterpret_cast<const char*>(a), false);
            if (!movie) return -1;
            window->width = movie->width();
            window->height = movie->height() * movie->y_scale();
            window->movie_output = reinterpret_cast<void*>(b);
            if (!window->movie_output) {
                window->owned = dk_malloc(static_cast<std::size_t>(window->width) * window->height);
                if (!window->owned) return -1;
                window->movie_output = window->owned;
            } else {
                window->draw_width = static_cast<int>(c);
                window->draw_height = static_cast<int>(d);
            }
            window->movie = movie.release();
            draw_frame();
            break;
        }
        case 2:
            delete window->movie;
            window->movie = nullptr;
            break;
        case 3:
            if (window->movie && window->movie->frame_elapsed()) {
                const auto next = window->movie->advance();
                if (next == movie::Movie::Step::frame ||
                    (next == movie::Movie::Step::end && (window->flags & 0x80000U) && window->movie->rewind())) {
                    draw_frame();
                } else {
                    return redwinSendMsg(window, 2, 0, 0, 0, 0);
                }
            }
            break;
        case 16:
            if (window->owned) {
                TILE_BITMAP source{static_cast<std::uint8_t*>(window->owned), 0, window->width, window->height};
                Graph_BmpCopy(Backbuf_GetBackbuffer(), nullptr, nullptr, window->x, window->y, &source,
                              0, 0, source.width, source.height);
            }
            break;
    }
    return redwinProcDefault(window, message, a, b, c, d);
}

void redsmkShutdown() {}

int redsmkStartup() {
    return redwinClassInit(anim_class, redsmkProcANIM);
}

REDWIN_WINDOW* redsmkInit(REDWIN_WINDOW* window, RedSmkWord a, RedSmkWord b, RedSmkWord c, RedSmkWord d,
               RedSmkWord e, RedSmkWord f, RedSmkWord g, RedSmkWord h, RedSmkWord i) {
    return redwinInit(anim_class, window, static_cast<unsigned>(a),
                      static_cast<int>(b), static_cast<int>(c), static_cast<int>(d), static_cast<int>(e),
                      f, g, h, i);
}

void redsmkDirectSmackToBuffer_Intro(void* pixels, int pitch, int height, void* context) {
    redsmkDirectSmackToBuffer(pixels, pitch, height, context);
}

void redsmkDirectSmackToBuffer(void* pixels, int pitch, int height, void* context) {
    if (auto* movie = static_cast<movie::Movie*>(context))
        centered(*movie, pixels, std::min(pitch, screen_width), std::min(height, screen_height), pitch, 0, 0, 1);
}

void redsmkDirectSmackDoFrame(void* pixels, int pitch, int height, void* context) {
    redsmkDirectSmackToBuffer(pixels, pitch, height, context);
}

void redsmkPlayMovie(const char* filename, int x, int y) {
    play_movie(filename, x, y, movie::Playback::standard);
}

void redsmkPlayMenuTransition(const char* filename) {
    play_movie(filename, 0, 0, movie::Playback::menu_transition);
}

int redsmkPlayIntro(const char* filename) {
    standalone_startup_stage(filename);
    // Advanced: an MP4 with the same name next to the SMK plays instead.
    std::string mp4 = filename;
    if (const auto dot = mp4.find_last_of('.'); dot != std::string::npos && mp4.find_last_of("\\/") < dot) {
        mp4.replace(dot, std::string::npos, ".mp4");
        clear_screen();
        if (adv::PlayMp4(mp4.c_str(), [] { return movie_interrupted(); })) {
            clear_screen();
            drain_skip_click();
            reset_input();
            return 1;
        }
    }
    return play_movie(filename, 0, 0, movie::Playback::intro);
}

} // namespace dk
