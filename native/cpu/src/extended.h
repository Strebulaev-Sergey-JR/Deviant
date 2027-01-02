// The numbers of 80 bits of the x87 unit, worked out by hand for where more than the 53 bits of a
// double count. Only for what is finite: the rest comes out the same with doubles.
#pragma once
#include <cstdint>

namespace cpu::extended {

struct Number {
    uint64_t mantissa = 0;  // with the bit before the point as its highest
    uint16_t top = 0;       // the sign and the exponent
};

// They round and keep as many bits as the control word of the unit says. False where the numbers
// are such that this is not for them: infinite ones, no numbers, and zeros where nothing is left to round.
bool add(const Number& a, const Number& b, uint32_t control, Number& result);
bool multiply(const Number& a, const Number& b, uint32_t control, Number& result);
bool divide(const Number& a, const Number& b, uint32_t control, Number& result);
bool squareRoot(const Number& a, uint32_t control, Number& result);
// -1, 0 or 1, and 2 where one of them is no number.
int compare(const Number& a, const Number& b);
Number ofWhole(int64_t value);
// Rounded as `rounding` says, the way the control word numbers them. What does not fit comes out
// as the smallest number there is.
int64_t toWhole(const Number& value, uint32_t rounding);

}  // namespace cpu::extended
