#pragma once

#include "handheld_input.h"

#include <SDL3/SDL.h>

#include <optional>
#include <utility>

namespace dk {

class VideoTouch {
public:
    bool active() const { return contact_.has_value(); }
    void reset() { contact_.reset(); }

    template<class CanStart, class Project, class Move, class Button>
    void handle(const SDL_TouchFingerEvent& event, CanStart can_start, Project project,
                Move move, Button button) {
        const auto id = std::pair{event.touchID, event.fingerID};
        const bool down = event.type == SDL_EVENT_FINGER_DOWN;
        if (down) {
            if (contact_ || !can_start()) return;
        } else if (!contact_ || contact_->id != id) {
            return;
        }

        if (event.type == SDL_EVENT_FINGER_UP) {
            // Some SDL backends zero the coordinates on lift. Release where
            // this contact last moved the cursor, without projecting or moving.
            button(false, static_cast<Uint32>(SDL_NS_TO_MS(event.timestamp)), contact_->point);
            reset();
            return;
        }

        const auto point = project(event.x, event.y);
        if (!point) return;
        contact_ = Contact{id, *point};
        move(*point, down);
        if (down) button(true, static_cast<Uint32>(SDL_NS_TO_MS(event.timestamp)), *point);
    }

private:
    struct Contact {
        std::pair<SDL_TouchID, SDL_FingerID> id;
        PadPoint point;
    };

    std::optional<Contact> contact_;
};

} // namespace dk
