// When a frame is given away, when the game may begin the next one, and how fast the screen really is.
//
// Here is only what is reckoned from the times, in microseconds of any clock, so that it can be tried
// out against games, chips and screens that are made up.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>

namespace gd {

// For how long the screen shows a picture. What Windows is told need not be so: a phone may keep its
// screen slower, for the battery or because its owner wants it so.
class Rhythm {
public:
    // How much later than the frame before it a frame was seen.
    void seen(int64_t later) {
        if (later < 2000 || later > 200'000) return;
        gaps_[count_++ % std::size(gaps_)] = float(later);
    }

    uint32_t period(uint32_t said) const {
        if (count_ < std::size(gaps_) || fits(float(said))) return said;
        for (float rate : {60.f, 90.f, 120.f, 144.f})
            if (fits(1e6f / rate)) return uint32_t(1e6f / rate);
        return said;
    }

private:
    // Whether frames were seen for one picture of that length, or two, or more.
    bool fits(float period) const {
        float off = 0;
        for (float g : gaps_) off += std::fabs(g - period * std::max(1.f, std::round(g / period)));
        return off / float(std::size(gaps_)) < period * 0.12f;
    }

    float gaps_[24] = {};
    uint32_t count_ = 0;
};

// What a time usually is: the middle one of the last few, so that a single long one changes nothing and a
// lasting change is believed after three.
class Usual {
public:
    void add(float value) { last_[count_++ % MANY] = value; }
    void shrink(float part) {
        for (float& v : last_) v -= v * part;
    }
    float value() const {
        float sorted[MANY] = {};
        const uint32_t count = std::min(count_, MANY);
        std::copy_n(last_, count, sorted);
        std::sort(sorted, sorted + count);
        return count ? sorted[count / 2] : 0;
    }

private:
    static constexpr uint32_t MANY = 5;
    float last_[MANY] = {};
    uint32_t count_ = 0;
};

class Pace {
public:
    // What became of a frame.
    struct Frame {
        int64_t begun = 0, held = 0;   // when the game began with it, and for how long it was kept from that
        int64_t given = 0;             // when it was given away
        int64_t ready = 0, taken = 0;  // when it was recorded, and when the chip and the screen had room for it
    };

    // A frame is ready to be given away: for how long it is kept first. [period]: how long the screen shows
    // a picture, [interval]: for how many of them the game wants it to be seen, [busy]: how long the chip
    // needs for a frame.
    int64_t show(int64_t now, uint32_t period, uint32_t interval, uint32_t busy) {
        const int64_t took = now - shown_;
        const bool follows = shown_ && took < PAUSE;
        if (follows) {
            // While frames are kept there is time over, and what is really needed decides.
            const float needed = times_ > 1 ? std::max(float(took - rested_), float(busy)) : float(took);
            need_ += (needed - need_) / float(seen_ = std::min(seen_ + 1, 16u));
            apart_ += (std::fabs(needed - need_) - apart_) / 16;
            choose(float(period));
        }
        const uint32_t times = interval > 1 ? interval : times_;
        every_ = times > 1 ? int64_t(times) * period : 0;
        due_ += int64_t(times) * period;
        const int64_t late = now - due_;
        if (every_ && follows && late > 0) margin_ = std::min(margin_ + float(std::min(late, rested_)), float(every_));
        // Behind a frame that came a little late the next one still comes in time. After one that came
        // much later nothing has to be caught up with.
        if (times < 2 || !shown_ || late > period / 2) due_ = now;
        shown_ = std::max(now, due_);
        if (begun_) game_.add(float(now - begun_));
        return shown_ - now;
    }

    // The frame that show() was asked about last. The two times that are missing are found out later.
    Frame frame() const { return {begun_, rested_, shown_}; }

    // A frame was taken. Each is told of once, in their order.
    void taken(const Frame& frame) {
        const int64_t gap = frame.taken - last_.taken, waited = frame.taken - frame.ready;
        if (last_.taken && gap < PAUSE) {
            const float each = each_.value();
            owed_ = std::min(owed_ + float(frame.held), each);
            if (waited > 100) {
                // It lay there until there was room, so it is the chip or the screen that sets the pace.
                each_.add(float(gap));
                owed_ = std::min(owed_, std::max(0.f, each_.value() - float(waited)));
            } else {
                // They had to wait for it, as far as the game was held back that is why. But when frames
                // are given away at moments of their own, show() sees which come late.
                if (!every_ && each > 0 && float(gap) > each) {
                    margin_ = std::min(margin_ + std::min(float(gap) - each, owed_), each);
                    owed_ = 0;
                }
                // And perhaps they have become quicker, which cannot be seen while they wait.
                each_.shrink(1 / 16.f);
            }
            // In the long run as much is taken from the margin as late frames add to it: a hundredth of
            // the time is what holding back may cost.
            margin_ = std::max(LEAST, margin_ - std::max(each_.value(), float(every_)) * 0.01f);
        }
        recording_.add(float(frame.ready - frame.given));
        last_ = frame;
    }

    // The game may go on: for how long it had better not begin the next frame.
    //
    // A game that is quicker than the chip or the screen fills the queue before them, and what the player
    // does is seen only when all of that has been drawn. So the next frame begins as late as it can and
    // still be ready when there is room for it: the game looks at the buttons later, and nothing is drawn
    // later. How much sooner than that it has to begin, as not all frames take equally long, is learnt from
    // those that came too late.
    int64_t hold(int64_t now) {
        int64_t due = 0;
        if (begun_ && now - begun_ < PAUSE) {
            const float game = game_.value(), recording = recording_.value(), each = each_.value();
            if (each > 0) {
                const int64_t before = last_.begun == begun_ ? last_.taken : std::max(shown_ + int64_t(recording), last_.taken + int64_t(each));
                due = before + int64_t(each - margin_ - game - recording);
            }
            if (every_) due = std::max(due, shown_ + every_ - int64_t(margin_ + game));
        }
        rested_ = due - now >= 200 ? std::min<int64_t>(due - now, PAUSE / 2) : 0;
        begun_ = now + rested_;
        slack_[frames_++ % std::size(slack_)] = uint32_t(rested_ + std::clamp<int64_t>(last_.taken - last_.ready, 0, PAUSE));
        return rested_;
    }

    // How long the game takes for a frame, from when it may begin with it to when it gives it away.
    float game() const { return game_.value(); }

    // For how long at least the game has waited for others in each of the last frames.
    uint32_t slack() const { return *std::min_element(std::begin(slack_), std::end(slack_)); }

private:
    // Shown now for two pictures of the screen and now for three, frames stutter however many there are.
    // Where it takes only a little off their number, each is shown for as long as the others. But frames
    // that themselves take now longer and now shorter do not become even by that, only fewer.
    void choose(float period) {
        const uint32_t fits = uint32_t(std::max(1.f, std::ceil(need_ / period - 0.02f)));
        const bool same = fits == times_, few = need_ * (same ? 1.16f : 1.1f) < float(fits) * period, steady = apart_ < period * (same ? 0.35f : 0.25f);
        const uint32_t wanted = fits >= 2 && fits <= 4 && !few && steady ? fits : 1;
        differs_ = wanted == times_ ? 0 : differs_ + 1;
        if (differs_ < (times_ > 1 ? 30u : 90u)) return;
        times_ = wanted;
        differs_ = seen_ = 0;
    }

    static constexpr int64_t PAUSE = 200'000;  // a frame that takes longer says nothing about the next
    static constexpr float LEAST = 1500;
    int64_t shown_ = 0, due_ = 0, begun_ = 0, rested_ = 0, every_ = 0;
    float need_ = 0, apart_ = 0;  // how long a frame takes, and how far most are from that
    // How long the game takes for a frame, a thread of ours to record it, and the chip or the screen until
    // there is room for the next one.
    Usual game_, recording_, each_;
    float margin_ = LEAST;
    float owed_ = 0;  // how much sooner the last frames could have come if none had been held back
    Frame last_;
    uint32_t times_ = 1, differs_ = 0, seen_ = 0, frames_ = 0;
    uint32_t slack_[8] = {};
};

}  // namespace gd
