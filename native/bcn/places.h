// Where in the numbers that tables.cpp works out each part lies, in words. For C++ and for the shaders.
#define TRITS 0      // five digits of base 3 as a byte, 243 of them
#define QUINTS 61    // three digits of base 5 as a byte, 125
#define COLORS 93    // for each way to count colours the nearest there is to 0 to 255: code, value << 8; two in a word
#define WEIGHTS 1245 // for each way to count weights the nearest to 0 to 64: code, value << 8
#define SPLITS 1635  // seed, texels of the second line << 16: for the shapes of two lines, then of three
#define EVEN 1891    // EAC for even steps: way, factor << 4, base << 8; eight numbers of three bits. By steps and span
#define TABLE_WORDS 2915

// The ways to count, by how many levels there are.
#define COLORS_16 0
#define COLORS_24 1
#define COLORS_32 2
#define COLORS_40 3
#define COLORS_48 4
#define COLORS_96 5
#define COLORS_160 6
#define COLORS_192 7
#define COLORS_256 8
#define WEIGHTS_4 0
#define WEIGHTS_5 1
#define WEIGHTS_6 2
#define WEIGHTS_8 3
#define WEIGHTS_12 4
#define WEIGHTS_16 5
