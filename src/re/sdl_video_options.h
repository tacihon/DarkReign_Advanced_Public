#pragma once

#include <string>
#include <string_view>

namespace dk::sdl_video {

struct Config {
    bool fullscreen = false;        // Default: bordered 640x480 resizable window
    bool borderless = false;
    int scale = 1;                  // Initial window size multiplier and gameplay resolution divisor (1..4)
    bool linear_filter = false;     // Default: crisp nearest-neighbor scaling
    int filter = -1;                // 0..4 from --nearest/--linear/--filter=N; -1 = dkreign_Advanced.ini
    bool mode_given = false;        // --fullscreen/--windowed/--borderless on the command line
    bool scale_given = false;       // --scale=N on the command line
    bool no_mouse_capture = false;
};

enum class OptionsResult {
    None,
    Configured,
    RetiredSoftwareRenderer,
};

namespace detail {
inline Config active_config{};
}

[[nodiscard]] inline const Config& GetConfig() noexcept { return detail::active_config; }
inline void SetConfig(const Config& config) noexcept { detail::active_config = config; }

// Strip recognized SDL3 display options from a Windows command line before it
// reaches Tactics_WinMain's legacy MAX_PATH buffer. Leaves quoted values and all
// unknown/legacy Dark Reign arguments intact. A retired option stops parsing
// and the caller must reject the command line.
[[nodiscard]] inline OptionsResult ConsumeOptions(std::string& command, Config& config) {
    const auto separator = [](char c) { return c == ' ' || c == '\t'; };
    const auto apply_token = [&](std::string_view token) -> bool {
        if (token == "--fullscreen") {
            config.fullscreen = true;
            config.borderless = false;
            config.mode_given = true;
            return true;
        }
        if (token == "--windowed") {
            config.fullscreen = false;
            config.borderless = false;
            config.mode_given = true;
            return true;
        }
        if (token == "--borderless") {
            config.borderless = true;
            config.fullscreen = false;
            config.mode_given = true;
            return true;
        }
        if (token == "--linear") {
            config.linear_filter = true;
            config.filter = 1;
            return true;
        }
        if (token == "--nearest") {
            config.linear_filter = false;
            config.filter = 0;
            return true;
        }
        constexpr std::string_view filter_prefix = "--filter=";
        if (token.size() == filter_prefix.size() + 1 && token.starts_with(filter_prefix)) {
            const char digit = token.back();
            if (digit >= '0' && digit <= '4') {
                config.filter = digit - '0';
                config.linear_filter = config.filter != 0;
                return true;
            }
        }
        if (token == "--no-mouse-capture") {
            config.no_mouse_capture = true;
            return true;
        }
        constexpr std::string_view scale_prefix = "--scale=";
        if (token.size() == scale_prefix.size() + 1 && token.starts_with(scale_prefix)) {
            const char digit = token.back();
            if (digit >= '1' && digit <= '4') {
                config.scale = digit - '0';
                config.scale_given = true;
                return true;
            }
        }
        return false;
    };

    bool found = false;
    bool have_argument = false;
    std::size_t cursor = 0;
    while (cursor < command.size()) {
        const auto whitespace = cursor;
        while (cursor < command.size() && separator(command[cursor])) ++cursor;
        if (cursor == command.size()) break;
        const auto begin = cursor;
        bool quoted = false;
        std::string decoded;
        while (cursor < command.size() && (quoted || !separator(command[cursor]))) {
            const auto slash_start = cursor;
            while (cursor < command.size() && command[cursor] == '\\') ++cursor;
            auto slashes = cursor - slash_start;
            if (cursor < command.size() && command[cursor] == '"') {
                decoded.append(slashes / 2, '\\');
                ++cursor;
                if (slashes % 2) decoded.push_back('"');
                else if (quoted && cursor < command.size() && command[cursor] == '"') {
                    decoded.push_back('"');
                    ++cursor;
                } else quoted = !quoted;
            } else {
                decoded.append(slashes, '\\');
                if (cursor < command.size() && (quoted || !separator(command[cursor])))
                    decoded.push_back(command[cursor++]);
            }
        }
        if (decoded == "--software-renderer") return OptionsResult::RetiredSoftwareRenderer;
        if (apply_token(decoded)) {
            const auto erase_begin = have_argument ? whitespace : begin;
            if (!have_argument)
                while (cursor < command.size() && separator(command[cursor])) ++cursor;
            command.erase(erase_begin, cursor - erase_begin);
            cursor = erase_begin;
            found = true;
        } else {
            have_argument = true;
        }
    }
    return found ? OptionsResult::Configured : OptionsResult::None;
}

} // namespace dk::sdl_video
