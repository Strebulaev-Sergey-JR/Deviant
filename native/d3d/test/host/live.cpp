// The settings that change while a game runs, see src/live.h.
#include "../../src/live.h"

#include <cstdio>

using namespace gd::live;

static int failed;
#define CHECK(what) \
    if (!(what)) printf("line %d: %s\n", __LINE__, #what), failed = 1

int main() {
    Values v;
    v.skip = 1;
    parse("fps=30\nqueue=1\n", v);
    CHECK(v.fps == 30 && v.shortQueue && v.skip == 1 && !v.small);
    parse("fps=0\nskip=0\nsmall=1\nqueue=0", v);
    CHECK(v.fps == 0 && !v.shortQueue && v.skip == 0 && v.small);
    parse("skip=9\n", v);
    CHECK(v.skip == 0);

    Limiter limit;
    CHECK(limit.wait(1000, 0) == 0);
    CHECK(limit.wait(1000, 50) == 0);
    CHECK(limit.wait(6000, 50) == 15000);   // one frame after the first
    CHECK(limit.wait(90000, 50) == 0);      // late, nothing to catch up with
    CHECK(limit.wait(90000, 100) == 0);     // raised: what was due for the old limit is not waited for
    CHECK(limit.wait(90000, 100) == 10000);
    CHECK(limit.wait(200000, 25) == 0);     // lowered
    CHECK(limit.wait(200000, 25) == 40000);
    return failed;
}
