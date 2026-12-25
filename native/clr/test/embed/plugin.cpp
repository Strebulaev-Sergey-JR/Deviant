// A library a game brings along: x64 code in a game, called by its C# code directly.
#include <algorithm>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C" __attribute__((visibility("default")))
#endif

struct Large { double a, b, c, d; };
struct Small { int a; };
struct Vector { float x, y, z; };
using Callback = int (*)(int number, float real, const char* text, Vector* place);

EXPORT int plugin_add(int a, int b, int c, int d, int e, int f) { return a + b + c + d + e + f; }
EXPORT double plugin_real(double a, float b, int c, double d, float e, double f) { return a + b + c + d + e + f; }
EXPORT Large plugin_large(Large value, Small small, Vector place) { return {value.a + small.a + place.x, value.b * place.y, value.c + 10 + place.z, value.d}; }
EXPORT int plugin_text(const char* text, char* back, int room) {
    const int length = int(strlen(text));
    for (int n = 0; n < length && n < room - 1; n++) back[n] = text[length - 1 - n];
    back[length] = 0;
    return length;
}
EXPORT int plugin_calls(Callback function, int times) {
    Vector place{};
    int sum = 0;
    for (int n = 1; n <= times; n++) sum += function(n, 0.5f, "abc", &place);
    return place.x == 6 ? sum : -1;
}
// Something that goes wrong for good, in a library the C# code of a game has called.
EXPORT int plugin_fails(int how) { return *reinterpret_cast<volatile int*>(uintptr_t(how) * 16); }
EXPORT int plugin_sort(int* numbers, int count) { std::sort(numbers, numbers + count); return count; }
