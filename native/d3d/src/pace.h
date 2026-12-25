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

class Pace {
public:
    // A frame is ready to be given away: for how long it is kept first. [period]: how long the screen shows
    // a picture, [interval]: for how many of them the game wants it to be seen, [busy]: how long the chip
    // needs for a frame.
    int64_t show(int64_t now, uint32_t period, uint32_t interval, uint32_t busy) {
        const int64_t took = now - shown_;
        if (shown_ && took < PAUSE) {
            // While frames are kept there is time over, and what is really needed decides.
            need_ += ((times_ > 1 ? std::max(float(took - rested_), float(busy)) : float(took)) - need_) / float(seen_ = std::min(seen_ + 1, 16u));
            choose(float(period));
        }
        const uint32_t times = interval > 1 ? interval : times_;
        due_ += int64_t(times) * period;
        // Behind a frame that came a little late the next one still comes in time. After one that came
        // much later nothing has to be caught up with.
        if (times < 2 || !shown_ || now - due_ > period / 2) due_ = now;
        shown_ = std::max(now, due_);
        return kept_ = shown_ - now;
    }

    // The game may go on: for how long it had better not begin the next frame. [waited]: for how long the
    // last frame lay finished before the chip or the screen took it.
    //
    // A game that is quicker than they are fills the queue before them, and what the player does is seen
    // only when all of that has been drawn. So the next frame begins as long after this one as the ones
    // before did, only later by as much as this one came too early: the game looks at the buttons later,
    // and nothing is drawn later.
    int64_t hold(int64_t now, uint32_t waited) {
        const int64_t early = waited + kept_, took = now - begun_;
        if (!begun_ || took > PAUSE) {
            begun_ = now;
            return rested_ = 0;
        }
        apart_ += (std::fabs(float(early) - early_) - apart_) / 16;
        early_ += (float(early) - early_) / 4;
        // So much stays in the queue, for frames that take longer than the one before.
        const float margin = 1500 + 3 * apart_;
        const int64_t due = begun_ + int64_t(time_ + (std::min(early_, time_) - margin) * 0.2f);
        // A frame that nobody had to wait for shows that it is the game that takes the time.
        rested_ = early > 200 && due - now >= 200 ? std::min<int64_t>(due - now, PAUSE / 2) : 0;
        time_ += (float(now + rested_ - begun_) - time_) / 16;
        begun_ = now + rested_;
        slack_[frames_++ % std::size(slack_)] = uint32_t(rested_ + waited);
        return rested_;
    }

    // For how long at least the game has waited for others in each of the last frames.
    uint32_t slack() const { return *std::min_element(std::begin(slack_), std::end(slack_)); }

private:
    // Shown now for two pictures of the screen and now for three, frames stutter however many there are.
    // Where it takes only a little off their number, each is shown for as long as the others.
    void choose(float period) {
        const uint32_t fits = uint32_t(std::max(1.f, std::ceil(need_ / period - 0.02f)));
        const uint32_t wanted = fits >= 2 && fits <= 4 && need_ * (fits == times_ ? 1.16f : 1.1f) >= float(fits) * period ? fits : 1;
        differs_ = wanted == times_ ? 0 : differs_ + 1;
        if (differs_ < (times_ > 1 ? 30u : 90u)) return;
        times_ = wanted;
        differs_ = seen_ = 0;
    }

    static constexpr int64_t PAUSE = 200'000;  // a frame that takes longer says nothing about the next
    int64_t shown_ = 0, due_ = 0, kept_ = 0, begun_ = 0, rested_ = 0;
    float need_ = 0, time_ = 0, early_ = 0, apart_ = 0;
    uint32_t times_ = 1, differs_ = 0, seen_ = 0, frames_ = 0;
    uint32_t slack_[8] = {};
};

}  // namespace gd
