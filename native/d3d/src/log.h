// What goes wrong is said in Wine's log, where the app's report finds it.
#pragma once

namespace gd {

[[gnu::format(printf, 1, 2)]] void log(const char* format, ...);
// The same message is said only a few times.
[[gnu::format(printf, 2, 3)]] void logSome(int& said, const char* format, ...);

}  // namespace gd

#define GD_LOG_SOME(...)               \
    do {                               \
        static int said = 0;           \
        gd::logSome(said, __VA_ARGS__); \
    } while (0)
