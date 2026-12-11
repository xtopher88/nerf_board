// Button event state machine. See buttons.h. The logic follows inputs.cpp's step().
#include "engine/buttons.h"

namespace engine {

const char* name(ButtonEvent e) {
    switch (e) {
        case ButtonEvent::Press: return "press";
        case ButtonEvent::Release: return "release";
        case ButtonEvent::Click: return "click";
        case ButtonEvent::Double: return "double";
        case ButtonEvent::Hold: return "hold";
        case ButtonEvent::Repeat: return "repeat";
    }
    return "?";
}

void ButtonFsm::reset() {
    Timing t = timing_;
    *this = ButtonFsm();
    timing_ = t;
}

void ButtonFsm::begin_held(int64_t t) {
    reset();
    down_ = true;
    down_at_start_ = true;
    down_at_ = t;
}

void ButtonFsm::set(bool down, int64_t t, const Emit& emit) {
    tick(t, emit);  // anything due before this edge comes first
    if (down == down_) return;
    down_ = down;
    if (down) {
        down_at_ = t;
        held_ = false;
        repeats_ = 0;
        second_ = click_pending_;  // pressed again inside the double-click window
        click_pending_ = false;
        emit(ButtonEvent::Press, t, 0, 0);
        return;
    }
    const uint32_t held_ms = static_cast<uint32_t>(t - down_at_);
    if (down_at_start_) {
        down_at_start_ = false;
        second_ = false;
        return;
    }
    emit(ButtonEvent::Release, t, held_ms, 0);
    if (held_) {
        second_ = false;
    } else if (second_) {
        second_ = false;
        emit(ButtonEvent::Double, t, held_ms, 0);
    } else {
        click_pending_ = true;
        released_at_ = t;
        last_held_ = held_ms;
    }
}

void ButtonFsm::tick(int64_t t, const Emit& emit) {
    if (down_ && !down_at_start_) {
        if (!held_ && t - down_at_ >= timing_.hold_ms) {
            held_ = true;
            second_ = false;
            const int64_t at = down_at_ + timing_.hold_ms;
            next_repeat_ = at + timing_.repeat_ms;
            emit(ButtonEvent::Hold, at, timing_.hold_ms, 0);
        }
        while (held_ && t >= next_repeat_) {
            const int64_t at = next_repeat_;
            next_repeat_ += timing_.repeat_ms;
            emit(ButtonEvent::Repeat, at, static_cast<uint32_t>(at - down_at_), ++repeats_);
        }
    }
    if (click_pending_ && t - released_at_ >= timing_.double_ms) {
        click_pending_ = false;
        emit(ButtonEvent::Click, released_at_ + timing_.double_ms, last_held_, 0);
    }
}

int64_t ButtonFsm::next_due() const {
    int64_t due = -1;
    auto take = [&](int64_t x) {
        if (due < 0 || x < due) due = x;
    };
    if (down_ && !down_at_start_) take(held_ ? next_repeat_ : down_at_ + timing_.hold_ms);
    if (click_pending_) take(released_at_ + timing_.double_ms);
    return due;
}

}  // namespace engine
