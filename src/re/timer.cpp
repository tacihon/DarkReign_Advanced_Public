#include "timer.h"

#include "dk_globals.h"

#include <SDL3/SDL.h>

#include <bit>

namespace dk {
namespace {

int ticks() {
    return std::bit_cast<int>(static_cast<std::uint32_t>(SDL_GetTicks() / 10));
}

int difference(int lhs, int rhs) {
    return std::bit_cast<int>(static_cast<std::uint32_t>(lhs) - static_cast<std::uint32_t>(rhs));
}

} // namespace

// 0x00471A90
int Timer_TimeAgain(int* start, int delay) {
    const auto now = ticks();
    if (difference(now, *start) < delay) return 0;
    *start = now;
    return 1;
}

// 0x00471AC0
int Timer_TimePassed(int start, int delay) {
    return difference(ticks(), start) >= delay;
}

// 0x00471AF0
int Timer_Left(int start, int delay) {
    return difference(delay, difference(ticks(), start));
}

// 0x00471B10
int Timer_Set(int* start) {
    const auto now = ticks();
    *start = now;
    return now;
}

// 0x00471B30
int Timer_Get() {
    return ticks();
}

// 0x00471B40
std::uint32_t Timer_get_ms() {
    return static_cast<std::uint32_t>(SDL_GetTicks());
}

// 0x00471B50
std::uint8_t Timer_time_lapsed_ms(std::uint32_t start, std::uint32_t delay, std::uint32_t* now) {
    const auto millis = Timer_get_ms();
    if (now) *now = millis;
    return millis - start >= delay;
}

// 0x00471B80
std::uint32_t Timer_GetCycles() {
    return timer_cycles();
}

// 0x00471B90
int Timer_CyclesDone(std::uint32_t* start, std::uint32_t delay) {
    const auto previous = *start;
    if (timer_cycles() - previous < delay && timer_cycles() >= previous) return 0;
    *start = timer_cycles();
    return 1;
}

// 0x00471BC0
int Timer_CyclesDoneNoReset(std::uint32_t start, std::uint32_t delay) {
    const auto now = timer_cycles();
    return now - start >= delay || now < start;
}

// 0x00471BE0
void Timer_Wait(std::uint32_t delay) {
    const auto start = SDL_GetTicks();
    while (SDL_GetTicks() - start <= delay) SDL_Delay(1);
}

} // namespace dk
