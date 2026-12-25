// How large a scene is drawn, for the chip to be done with every frame before the screen wants it.
//
// The size goes in steps, and down quickly but up slowly: a step costs new images, and one that has to be
// taken back at once is seen. What a step will bring is reckoned from what the last one brought, as a part
// of each frame's work has nothing to do with the size.
#pragma once
#include <algorithm>
#include <cstdint>

namespace gd {

class Level {
public:
    static constexpr uint32_t COUNT = 6;
    // Of each side.
    static constexpr float SIDES[COUNT] = {1, 0.85f, 0.72f, 0.6f, 0.5f, 0.45f};

    uint32_t now() const { return level_; }

    // For each frame that is over: how long the chip was at work on it, how long after the one before it
    // was done, and how long the screen shows a picture, in microseconds; at which level it was drawn, and
    // the last level there may be, 0 when nothing in it can be drawn smaller.
    void frame(uint32_t busy, uint32_t interval, uint32_t period, uint32_t drawnAt, uint32_t lowest) {
        lowest = std::min(lowest, COUNT - 1);
        if (level_ > lowest) return set(lowest);
        // Frames that were on their way when the level changed, and the first ones after it.
        if (drawnAt != level_ || (level_ != from_ && skipped_++ < 4)) return;
        frames_++;
        seen_++;
        mean_ += (float(busy) - mean_) / float(std::min(seen_, 16u));
        if (rest_) rest_--;
        if (level_ != from_ && seen_ == 16 && learn()) return;

        const float time = float(period);
        // A chip that works for longer than the screen shows a picture, and it is the chip that the game waits for.
        const bool late = float(busy) > time * 0.92f && float(busy) > float(interval) * 0.85f;
        over_ = late ? over_ + 1 : over_ ? over_ - 1 : 0;
        if (over_ >= 20 && level_ < lowest && !rest_) return set(down(time, lowest));

        if (!level_) return;
        const float next = expected(level_ - 1);
        const bool room = next < time * 0.8f;
        // A chip with little to do runs slowly and so seems to have more to do than it has. Now and then it is worth a try.
        const bool perhaps = next < time * 1.1f && mean_ < time * 0.85f && float(interval) < time * 1.15f;
        calm_ = room ? calm_ + 4 : perhaps ? calm_ + 1 : 0;
        if (calm_ >= patience_ * 4) {
            wentUp_ = frames_;
            set(level_ - 1);
        }
    }

private:
    static float area(uint32_t level) { return SIDES[level] * SIDES[level]; }
    float expected(uint32_t level) const { return mean_ * (1 - share_ + share_ * area(level) / area(level_)); }

    uint32_t down(float time, uint32_t lowest) {
        // One that went up not long ago waits longer before it does so again.
        if (wentUp_ && frames_ - wentUp_ < 600) patience_ = std::min(patience_ * 2, 7200u);
        else patience_ = PATIENCE;
        uint32_t to = level_ + 1;
        while (to < lowest && to < level_ + 2 && expected(to) > time * 0.82f) to++;
        return to;
    }

    // What the last step has brought. True when it was for nothing and is taken back.
    bool learn() {
        const float changed = area(level_) / area(from_) - 1, brought = (mean_ - before_) / before_;
        if (level_ > from_ && brought > -0.03f) {
            // It is something else that takes the time.
            rest_ = tired_;
            tired_ = std::min(tired_ * 2, 60000u);
            const uint32_t back = from_;
            set(back);
            return true;
        }
        share_ = std::clamp(brought / changed, 0.15f, 1.f);
        from_ = level_;
        return false;
    }

    void set(uint32_t level) {
        if (level == level_) return;
        before_ = std::max(mean_, 1.f);
        from_ = level_;
        level_ = level;
        seen_ = skipped_ = over_ = calm_ = 0;
        mean_ = 0;
    }

    static constexpr uint32_t PATIENCE = 120;
    uint32_t level_ = 0, from_ = 0;  // now, and where the last step began until it is known what it brought
    uint32_t seen_ = 0, skipped_ = 0, over_ = 0, calm_ = 0, frames_ = 0, wentUp_ = 0;
    uint32_t patience_ = PATIENCE, rest_ = 0, tired_ = 1800;
    float mean_ = 0, before_ = 1, share_ = 0.75f;
};

}  // namespace gd
