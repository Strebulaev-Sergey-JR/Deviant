// How evenly and how soon frames are seen, with games, chips and screens made up for it.
#include "../../src/pace.h"

#include <cstdio>
#include <functional>
#include <vector>

static int failures = 0;
#define CHECK(condition) \
    do { \
        if (!(condition)) failures++, printf("%s:%d: not so: %s\n", __FILE__, __LINE__, #condition); \
    } while (0)

using Time = std::function<int64_t(uint32_t)>;
static Time always(int64_t t) {
    return [=](uint32_t) { return t; };
}

struct Run {
    double rate = 0, answer = 0;   // frames a second, and from the beginning of a frame to the eye in milliseconds
    double even = 0;               // the part of all frames that were shown for as long as most
    double longest = 0;
};

// The game works, a thread of ours records, the chip draws, and the screen shows three pictures one after
// the other. The figures are those of the second half.
static Run play(const char* name, int64_t period, uint32_t interval, const Time& game, const Time& record, const Time& chip) {
    constexpr uint32_t FRAMES = 4000;
    gd::Pace pace;
    uint32_t noise = 1;
    const auto about = [&](int64_t t) {
        noise = noise * 1103515245 + 12345;
        return t * 94 / 100 + t * 12 / 100 * (noise >> 16 & 255) / 255;
    };
    int64_t begin = 1000, free = 0, drawn = 0, taken[2] = {}, seen[2] = {}, waited = 0;
    std::vector<int64_t> shown, answers;
    for (uint32_t i = 0; i < FRAMES; i++) {
        const int64_t ready = begin + about(game(i));
        const int64_t given = ready + pace.show(ready, uint32_t(period), interval, uint32_t(chip(i)));
        const int64_t recorded = std::max(given, free) + about(record(i));
        // One picture is on the screen, one waits for it, and the third is free once that one is shown.
        const int64_t got = std::max(recorded, seen[0]);
        free = std::max(got, drawn);
        drawn = free + about(chip(i));
        const int64_t at = std::max((drawn / period + 1) * period, seen[1] + period);
        const int64_t back = std::max(given, taken[1]), before = waited;
        waited = free - recorded;
        taken[0] = taken[1];
        taken[1] = free;
        seen[0] = seen[1];
        seen[1] = at;
        shown.push_back(at);
        answers.push_back(at - begin);
        begin = back + pace.hold(back, uint32_t(before));
    }
    Run run;
    uint32_t times[9] = {};
    for (uint32_t i = FRAMES / 2; i < FRAMES; i++) {
        times[std::min<int64_t>((shown[i] - shown[i - 1]) / period, 8)]++;
        run.answer += double(answers[i]) / 1000 / (FRAMES / 2);
        run.longest = std::max(run.longest, double(answers[i]) / 1000);
    }
    run.even = double(*std::max_element(times, times + 9)) / (FRAMES / 2);
    run.rate = FRAMES / 2 * 1e6 / double(shown.back() - shown[FRAMES / 2 - 1]);
    printf("%-28s %5.1f a second, %5.1f%% alike, seen after %4.1f ms, at most %4.1f\n", name, run.rate, run.even * 100, run.answer, run.longest);
    return run;
}

int main() {
    // Quick games on screens of every kind: each picture is a new one, and none waits for long.
    for (int64_t period : {16667, 11111, 8333}) {
        const Run r = play("quick", period, 1, always(period * 3 / 10), always(1500), always(period * 4 / 10));
        CHECK(r.rate > 0.999e6 / double(period) && r.even > 0.999 && r.answer < 2.9e-3 * double(period));
    }
    {
        // Everything is all but as long as the screen shows a picture.
        const Run r = play("just quick enough", 11111, 1, always(10000), always(4000), always(10300));
        CHECK(r.rate > 89.5 && r.even > 0.99);
    }
    {
        // A slow chip is never kept waiting, and still not much lies before it.
        const Run r = play("slow chip", 11111, 1, always(10000), always(2000), always(30000));
        CHECK(r.rate > 33 && r.answer < 60);
    }
    {
        // Slower than the screen, but not by much: then every frame is shown for as long.
        const Run a = play("47 a second at 90", 11111, 1, always(21300), always(2000), always(12000));
        CHECK(a.rate > 44.9 && a.even > 0.97);
        const Run b = play("65 a second at 120", 8333, 1, always(15400), always(2000), always(9000));
        CHECK(b.rate > 59.9 && b.even > 0.98);
        const Run c = play("31 a second at 60", 16667, 1, always(32000), always(2000), always(15000));
        CHECK(c.rate > 29.9 && c.even > 0.98);
    }
    {
        // Where it would take many frames away, or could not be kept, all of them are shown.
        CHECK(play("40 a second at 90", 11111, 1, always(25000), always(2000), always(12000)).rate > 39.7);
        CHECK(play("44 a second at 90", 11111, 1, always(22700), always(2000), always(12000)).rate > 43.7);
        CHECK(play("80 a second at 90", 11111, 1, always(12500), always(2000), always(8000)).rate > 79.4);
    }
    {
        // Slower for a while and then quick again.
        const Run r = play("slow, then quick", 11111, 1, [](uint32_t i) { return i < 1000 ? 21300 : 5000; }, always(2000), always(5000));
        CHECK(r.rate > 89.9 && r.even > 0.999 && r.answer < 34);
    }
    {
        // Something takes long every now and then: only those frames are late.
        const Run r = play("now and then a long one", 11111, 1, [](uint32_t i) { return i % 100 ? 5000 : 60000; }, always(1500), always(5000));
        CHECK(r.even > 0.985 && r.rate > 85);
    }
    {
        // The game asks for every second picture and gets it, begun no sooner than needed.
        const Run r = play("every second at 90", 11111, 2, always(6000), always(2000), always(8000));
        CHECK(r.rate > 44.9 && r.rate < 45.1 && r.answer < 36);
    }
    {
        // The screen goes at 60 though Windows says 90, and the other way round, with moments that are told
        // a little late and frames that stay for two pictures now and then.
        uint32_t noise = 1;
        const auto told = [&](uint32_t said, int64_t period, uint32_t twice) {
            gd::Rhythm rhythm;
            int64_t at = 0, before = 0;
            for (uint32_t i = 1; i <= 48; i++) {
                noise = noise * 1103515245 + 12345;
                at += i % twice ? period : period * 2;
                const int64_t heard = at + (noise >> 16) % 1500;
                rhythm.seen(heard - before);
                before = heard;
            }
            return rhythm.period(said);
        };
        CHECK(told(11111, 16667, 5) == 16666);
        CHECK(told(16667, 11111, 5) == 11111);
        CHECK(told(11111, 8333, 5) == 8333);
        for (uint32_t said : {16667, 11111, 8333}) CHECK(told(said, said, 5) == said && told(said, said, 2) == said && told(said, said * 3, 100) == said);
        CHECK(gd::Rhythm().period(11111) == 11111);
    }
    printf("%d failed\n", failures);
    return failures != 0;
}
