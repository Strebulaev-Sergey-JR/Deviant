// Makes a translated shader shorter, and less exact where nobody can see it.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace gd {

// How near a colour has to come to what the shader asks for. What is off by a part of itself is never
// seen; what is off by a part of white is seen in the dark, once a target holds light and not its picture.
enum class Colours : uint8_t { Exact, Light, Picture };

// What is known of a shader only once it is part of a pipeline.
struct Wanted {
    uint32_t outputs = ~0u;     // the locations the next stage reads, a bit each
    Colours colours[8] = {};    // of a pixel shader: what each of its targets is good for
    // Of a pixel shader: its first bindings, a bit each, whose textures are known to hold colours and nothing
    // else. What comes of any other texture may be a place or a depth, and is worked out in full.
    uint32_t textures = 0;
};

// Registers become values, what is worked out twice is worked out once, and what nobody uses goes.
// A module with anything in it that is not known here comes back as it was. [reads] are the locations it
// still looks at, a bit each.
std::vector<uint32_t> optimise(const std::vector<uint32_t>& code, uint32_t& reads);
// The same shader for one pipeline: without what the next stage does not read, and with half the bits
// for colours that cannot be told apart from those with all of them.
std::vector<uint32_t> fitted(const std::vector<uint32_t>& code, const Wanted& wanted);

// What one number in a shader is made of. The others are named by where they are in a list.
struct Term {
    enum Kind : uint8_t {
        Unknown,
        Fixed,                                    // [bits]
        Constant,                                 // of the game's numbers at [binding], the one at [place]
        Texel,                                    // of the texture at [binding]
        Input,                                    // [place] is four times its location, and which of its four
        Sum, Difference, Product, Least, Most,    // of a and b; what is fixed of the last two is b
        Kept,                                     // a, between the fixed b and c
        Mixed,                                    // of a and b, the more of b the more c is
        Either,                                   // a or b
        Opposite, Size, Root, Rounded,            // of a
        Small,                                    // from -1 to 1, if a is a number at all
    };
    Kind kind = Unknown;
    uint16_t a = 0, b = 0, c = 0, binding = 0;
    uint32_t place = 0, bits = 0;
};
struct Terms {
    struct Output {
        uint32_t location;
        std::array<uint16_t, 4> lanes;
    };
    std::vector<Term> all = std::vector<Term>(1);   // the first is the unknown one
    std::vector<Output> outputs;                    // those that are given whole, and once whatever happens
};
// Takes apart what a shader gives to the next stage, or to the pictures it draws into.
Terms takenApart(const std::vector<uint32_t>& code);

// One of the game's numbers, and what it is. Of a texture: what that number of all its texels is.
struct Settled {
    uint16_t binding;
    uint32_t place, bits;
    bool operator==(const Settled&) const = default;
};
// What a pixel costs: how often it looks at a texture, and how many numbers it works out.
struct Cost {
    uint32_t looks = 0, work = 0;
    bool operator==(const Cost&) const = default;
    // A texture is far away: a look takes as long as several numbers.
    uint32_t all() const { return looks * 8 + work; }
};
// The same shader for as long as these numbers are what they are. It is what a compiler would have made of it
// had they been written in the shader itself: nothing times anything is nothing.
std::vector<uint32_t> settled(const std::vector<uint32_t>& code, const std::vector<Settled>& numbers, Cost& cost);
// The numbers a shader reads from places that are always the same, and those of the textures it samples.
std::vector<Settled> numbersOf(const std::vector<uint32_t>& code);

// Shaders are kept for as long as the game runs, so they are kept small.
std::vector<uint8_t> packed(const std::vector<uint32_t>& words);
std::vector<uint32_t> unpacked(const std::vector<uint8_t>& bytes);

}  // namespace gd
