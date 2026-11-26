#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>

enum class MouseKey { Left, Right, Up, Down, RightShift, RightControl, Count };
enum class CursorAspectRatio { Equal, Wide16By9, Wide16By10 };

struct MouseTuning {
    int cursorSpeed = 40;
    int cursorAcceleration = 25;
    int scrollSpeed = 50;
    CursorAspectRatio cursorAspectRatio = CursorAspectRatio::Equal;
};

class KeyCapture {
public:
    struct Result {
        bool swallow;
        bool send;
    };

    void StartWithHeldKey(MouseKey key) { states_[Index(key)] = State::Forwarded; }

    Result Apply(MouseKey key, bool down, bool enabled) {
        auto& state = states_[Index(key)];
        if (state == State::Up) {
            if (!down) return {};
            state = enabled ? State::Captured : State::Forwarded;
            return {enabled, enabled};
        }

        Result result{state != State::Forwarded, !down && state == State::Captured};
        if (!down) state = State::Up;
        return result;
    }

    void Stop() {
        for (auto& state : states_) {
            if (state == State::Captured) state = State::WaitForRelease;
        }
    }

private:
    enum class State { Up, Forwarded, Captured, WaitForRelease };
    static std::size_t Index(MouseKey key) { return static_cast<std::size_t>(key); }
    std::array<State, static_cast<std::size_t>(MouseKey::Count)> states_{};
};

class MouseKeys {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    bool HasDirection() const { return x_ != 0 || y_ != 0; }
    bool IsMoving() const { return HasDirection() && !scrolling_; }

    void SetTuning(MouseTuning tuning) { tuning_ = tuning; }

    template <typename Mouse>
    void Change(MouseKey key, bool down, Time now, Mouse& mouse) {
        auto& held = down_[static_cast<std::size_t>(key)];
        if (held == down) return;
        held = down;

        if (key == MouseKey::RightControl) {
            mouse.SetLeftButton(down);
            return;
        }

        if (IsMoving()) MoveCursor(now, mouse);
        const bool scroll = IsDown(MouseKey::RightShift);
        const bool arrow = key != MouseKey::RightShift;
        if (scroll && ((arrow && down) || (!arrow && HasArrow()))) shiftUsedForScroll_ = true;
        if (!scroll && !arrow) {
            if (!shiftUsedForScroll_) mouse.RightClick();
            shiftUsedForScroll_ = false;
        }

        const int x = IsDown(MouseKey::Right) - IsDown(MouseKey::Left);
        const int y = IsDown(MouseKey::Down) - IsDown(MouseKey::Up);
        const bool hadDirection = HasDirection();
        const bool moving = x != 0 || y != 0;
        const bool modeChanged = scroll != scrolling_;
        if (x != x_) remainderX_ = 0;
        if (y != y_) remainderY_ = 0;
        x_ = x;
        y_ = y;
        scrolling_ = scroll;
        if (!moving) return;

        const bool horizontalArrow = key == MouseKey::Left || key == MouseKey::Right;
        if (scroll && (!hadDirection || modeChanged || (arrow && down))) {
            const bool startingScroll = modeChanged || !hadDirection;
            const int horizontal = startingScroll || horizontalArrow ? x_ : 0;
            const int vertical = startingScroll || !horizontalArrow ? -y_ : 0;
            if (horizontal || vertical) {
                mouse.Scroll(horizontal, vertical);
                lastScroll_ = now;
            }
        } else if (!scroll) {
            if (!hadDirection || modeChanged) {
                movementStart_ = lastMove_ = now;
                remainderX_ = remainderY_ = 0;
            }
            if (arrow && down) {
                const int step = 1 + tuning_.cursorSpeed / 75;
                if (horizontalArrow && x_) mouse.MoveBy(x_ * step, 0);
                if (!horizontalArrow && y_) {
                    const double verticalStep = step * VerticalScale();
                    const int pixels = static_cast<int>(verticalStep + 0.5);
                    remainderY_ += (verticalStep - pixels) * y_;
                    mouse.MoveBy(0, y_ * pixels);
                }
            }
        }
    }

    template <typename Mouse>
    void Tick(Time now, Mouse& mouse) {
        if (!HasDirection()) return;
        if (scrolling_) {
            const double notchesPerSecond = 2.0 + 0.14 * tuning_.scrollSpeed;
            const auto interval = std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double>(1.0 / notchesPerSecond));
            const auto next = lastScroll_ + interval;
            if (now >= next) {
                mouse.Scroll(x_, -y_);
                lastScroll_ = now - next >= interval ? now : next;
            }
            return;
        }
        MoveCursor(now, mouse);
    }

    template <typename Mouse>
    void Stop(Mouse& mouse) {
        mouse.SetLeftButton(false);
        down_.fill(false);
        x_ = y_ = 0;
        remainderX_ = remainderY_ = 0;
        scrolling_ = shiftUsedForScroll_ = false;
    }

private:
    double VerticalScale() const {
        switch (tuning_.cursorAspectRatio) {
        case CursorAspectRatio::Wide16By9: return 9.0 / 16.0;
        case CursorAspectRatio::Wide16By10: return 10.0 / 16.0;
        default: return 1.0;
        }
    }

    double TravelAt(Time now) const {
        const double elapsed = std::chrono::duration<double>(now - movementStart_).count();
        const double strength = tuning_.cursorAcceleration / 100.0;
        const double ramp = 0.92 - 0.30 * strength;
        const double initialSpeed = 28.0 + 0.4 * tuning_.cursorSpeed;
        const double cruiseSpeed = (130.0 + 8.5 * tuning_.cursorSpeed) * (1.0 + strength * (1.25 + 2.75 * strength));
        const double t = std::min(elapsed / ramp, 1.0);

        // Integral of smootherstep so the distance is independent of the timer cadence.
        const double t2 = t * t;
        const double easedTime = ramp * t2 * t2 * (2.5 + t * (t - 3.0)) + std::max(elapsed - ramp, 0.0);
        return initialSpeed * elapsed + (cruiseSpeed - initialSpeed) * easedTime;
    }

    template <typename Mouse>
    void MoveCursor(Time now, Mouse& mouse) {
        if (now <= lastMove_) return;
        const auto from = std::max(lastMove_, now - std::chrono::milliseconds(36));
        lastMove_ = now;
        const double scale = x_ != 0 && y_ != 0 ? 0.707106781 : 1.0;
        const double distance = (TravelAt(now) - TravelAt(from)) * scale;
        remainderX_ += distance * x_;
        remainderY_ += distance * y_ * VerticalScale();
        const int dx = static_cast<int>(remainderX_);
        const int dy = static_cast<int>(remainderY_);
        remainderX_ -= dx;
        remainderY_ -= dy;
        if (dx || dy) mouse.MoveBy(dx, dy);
    }

    bool IsDown(MouseKey key) const { return down_[static_cast<std::size_t>(key)]; }
    bool HasArrow() const {
        return IsDown(MouseKey::Left) || IsDown(MouseKey::Right) ||
               IsDown(MouseKey::Up) || IsDown(MouseKey::Down);
    }

    std::array<bool, static_cast<std::size_t>(MouseKey::Count)> down_{};
    bool scrolling_ = false;
    bool shiftUsedForScroll_ = false;
    MouseTuning tuning_;
    int x_ = 0;
    int y_ = 0;
    Time movementStart_{};
    Time lastMove_{};
    Time lastScroll_{};
    double remainderX_ = 0;
    double remainderY_ = 0;
};
