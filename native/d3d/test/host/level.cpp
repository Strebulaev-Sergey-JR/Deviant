// How large a scene is drawn, against chips made up for it.
#include "../../src/level.h"

#include <cstdio>
#include <functional>
#include <vector>

static int failures = 0;
#define CHECK(condition) \
    do { \
        if (!(condition)) failures++, printf("%s:%d: not so: %s\n", __FILE__, __LINE__, #condition); \
    } while (0)

struct Run {
    std::vector<uint32_t> levels;
    uint32_t steps = 0, last = 0, late = 0;  // over the second half
};

// [fixed] and [whole]: what a frame takes whatever its size, and what goes with it, in microseconds.
// [slow]: how much slower the chip runs when it has little to do.
static Run play(uint32_t frames, uint32_t period, uint32_t game, uint32_t lowest, const std::function<std::pair<float, float>(uint32_t)>& work, bool slow = false) {
    gd::Level level;
    Run run;
    uint32_t onTheWay[2] = {}, noise = 1;
    for (uint32_t i = 0; i < frames; i++) {
        const uint32_t drawn = onTheWay[0];
        onTheWay[0] = onTheWay[1];
        onTheWay[1] = level.now();
        noise = noise * 1103515245 + 12345;
        const float side = gd::Level::SIDES[drawn], shake = 1 + float(noise >> 16 & 255) / 255 * 0.08f - 0.04f;
        auto [fixed, whole] = work(i);
        float busy = (fixed + whole * side * side) * shake;
        if (slow && busy < float(period) * 0.7f) busy = std::min(busy * 1.6f, float(period) * 0.75f);
        const uint32_t interval = std::max({uint32_t(busy), period, game});
        const uint32_t before = level.now();
        level.frame(uint32_t(busy), interval, period, drawn, lowest);
        run.levels.push_back(level.now());
        if (i < frames / 2) continue;
        run.steps += level.now() != before;
        run.late += busy > float(period);
        run.last = level.now();
    }
    return run;
}

int main() {
    // A quick chip draws everything as it is.
    Run r = play(6000, 11111, 0, 5, [](uint32_t) { return std::pair(2000.f, 6000.f); });
    for (uint32_t l : r.levels) CHECK(l == 0);
    // Too much for it by a half: it goes down, stays there, and is in time.
    r = play(20000, 11111, 0, 5, [](uint32_t) { return std::pair(3000.f, 13000.f); });
    CHECK(r.last >= 1 && r.last <= 3);
    CHECK(r.steps <= 6);
    CHECK(r.late < 400);
    // Three times too much: as far down as it goes, and no further.
    r = play(6000, 11111, 0, 5, [](uint32_t) { return std::pair(3000.f, 40000.f); });
    CHECK(r.last == 5 && r.steps == 0);
    r = play(6000, 11111, 0, 2, [](uint32_t) { return std::pair(3000.f, 40000.f); });
    CHECK(r.last == 2 && r.steps == 0);
    // The game itself is slower than the chip: nothing would be gained.
    r = play(6000, 11111, 33000, 5, [](uint32_t) { return std::pair(3000.f, 12000.f); });
    CHECK(r.last == 0 && r.steps == 0);
    // All of the time goes to something that has nothing to do with the size: it is not kept small for that.
    r = play(20000, 11111, 0, 5, [](uint32_t) { return std::pair(16000.f, 100.f); });
    uint32_t small = 0;
    for (uint32_t l : r.levels) small += l != 0;
    CHECK(small < 1000);
    // Nothing in it can be drawn smaller.
    r = play(6000, 11111, 0, 0, [](uint32_t) { return std::pair(3000.f, 40000.f); });
    CHECK(r.last == 0);
    // A heavy scene, and then a light one: it comes back to what the game wanted, also when the chip slows down.
    for (bool slow : {false, true}) {
        r = play(40000, 16667, 0, 5, [](uint32_t i) { return i < 4000 ? std::pair(4000.f, 26000.f) : std::pair(2000.f, 6000.f); }, slow);
        CHECK(r.levels[3999] >= 2);
        CHECK(r.last == 0);
        CHECK(r.steps <= 2);
    }
    // Between two steps it does not go to and fro.
    for (float whole = 9000; whole < 40000; whole += 500) {
        r = play(40000, 11111, 0, 5, [&](uint32_t) { return std::pair(2500.f, whole); });
        if (r.steps > 16) printf("with %.0f there are %u steps, the last to %u\n", double(whole), r.steps, r.last);
        CHECK(r.steps <= 16);
        CHECK(r.last == 5 || r.late < 2000);
    }
    printf("%d failed\n", failures);
    return failures != 0;
}
