// Runs the test pieces and programs on a real x86 processor and writes down what comes out.
// Usage: right CASES PROGRAM RESULTS
#include <sys/mman.h>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "cases.h"
#include "results.h"

extern "C" {
struct Frame {
    uint64_t gpr[16];
    uint64_t flags;
    uint64_t entry;
    uint8_t vector[16][16];
    uint64_t media[8];
    uint32_t control;
    uint32_t fractions87;
    uint32_t control87;
    uint8_t upper[16][16];  // at 476
} frame;
uint32_t standard = 0x1F80;
uint64_t outside;
void enterFrame();
void leaveFrame();
}

#ifdef __x86_64__
asm(R"(
.text
.globl enterFrame, leaveFrame
enterFrame:
    push %rbx; push %rbp; push %r12; push %r13; push %r14; push %r15
    mov %rsp, outside
    ldmxcsr frame+464
    movups frame+144, %xmm0
    movups frame+160, %xmm1
    movups frame+176, %xmm2
    movups frame+192, %xmm3
    movups frame+208, %xmm4
    movups frame+224, %xmm5
    movups frame+240, %xmm6
    movups frame+256, %xmm7
    movups frame+272, %xmm8
    movups frame+288, %xmm9
    movups frame+304, %xmm10
    movups frame+320, %xmm11
    movups frame+336, %xmm12
    movups frame+352, %xmm13
    movups frame+368, %xmm14
    movups frame+384, %xmm15
    vinsertf128 $1, frame+476, %ymm0, %ymm0
    vinsertf128 $1, frame+492, %ymm1, %ymm1
    vinsertf128 $1, frame+508, %ymm2, %ymm2
    vinsertf128 $1, frame+524, %ymm3, %ymm3
    vinsertf128 $1, frame+540, %ymm4, %ymm4
    vinsertf128 $1, frame+556, %ymm5, %ymm5
    vinsertf128 $1, frame+572, %ymm6, %ymm6
    vinsertf128 $1, frame+588, %ymm7, %ymm7
    vinsertf128 $1, frame+604, %ymm8, %ymm8
    vinsertf128 $1, frame+620, %ymm9, %ymm9
    vinsertf128 $1, frame+636, %ymm10, %ymm10
    vinsertf128 $1, frame+652, %ymm11, %ymm11
    vinsertf128 $1, frame+668, %ymm12, %ymm12
    vinsertf128 $1, frame+684, %ymm13, %ymm13
    vinsertf128 $1, frame+700, %ymm14, %ymm14
    vinsertf128 $1, frame+716, %ymm15, %ymm15
    movq frame+400, %mm0
    movq frame+408, %mm1
    movq frame+416, %mm2
    movq frame+424, %mm3
    movq frame+432, %mm4
    movq frame+440, %mm5
    movq frame+448, %mm6
    movq frame+456, %mm7
    cmpl $0, frame+468
    je 1f
    fninit
    fldcw frame+472
1:
    pushq frame+128
    popfq
    mov frame+0, %rax; mov frame+8, %rcx; mov frame+16, %rdx; mov frame+24, %rbx
    mov frame+40, %rbp; mov frame+48, %rsi; mov frame+56, %rdi
    mov frame+64, %r8; mov frame+72, %r9; mov frame+80, %r10; mov frame+88, %r11
    mov frame+96, %r12; mov frame+104, %r13; mov frame+112, %r14; mov frame+120, %r15
    mov frame+32, %rsp
    jmp *frame+136
leaveFrame:
    mov %rax, frame+0; mov %rcx, frame+8; mov %rdx, frame+16; mov %rbx, frame+24
    mov %rsp, frame+32; mov %rbp, frame+40; mov %rsi, frame+48; mov %rdi, frame+56
    mov %r8, frame+64; mov %r9, frame+72; mov %r10, frame+80; mov %r11, frame+88
    mov %r12, frame+96; mov %r13, frame+104; mov %r14, frame+112; mov %r15, frame+120
    mov outside, %rsp
    pushfq
    popq frame+128
    cld
    movups %xmm0, frame+144
    movups %xmm1, frame+160
    movups %xmm2, frame+176
    movups %xmm3, frame+192
    movups %xmm4, frame+208
    movups %xmm5, frame+224
    movups %xmm6, frame+240
    movups %xmm7, frame+256
    movups %xmm8, frame+272
    movups %xmm9, frame+288
    movups %xmm10, frame+304
    movups %xmm11, frame+320
    movups %xmm12, frame+336
    movups %xmm13, frame+352
    movups %xmm14, frame+368
    movups %xmm15, frame+384
    vextractf128 $1, %ymm0, frame+476
    vextractf128 $1, %ymm1, frame+492
    vextractf128 $1, %ymm2, frame+508
    vextractf128 $1, %ymm3, frame+524
    vextractf128 $1, %ymm4, frame+540
    vextractf128 $1, %ymm5, frame+556
    vextractf128 $1, %ymm6, frame+572
    vextractf128 $1, %ymm7, frame+588
    vextractf128 $1, %ymm8, frame+604
    vextractf128 $1, %ymm9, frame+620
    vextractf128 $1, %ymm10, frame+636
    vextractf128 $1, %ymm11, frame+652
    vextractf128 $1, %ymm12, frame+668
    vextractf128 $1, %ymm13, frame+684
    vextractf128 $1, %ymm14, frame+700
    vextractf128 $1, %ymm15, frame+716
    vzeroupper
    movq %mm0, frame+400
    movq %mm1, frame+408
    movq %mm2, frame+416
    movq %mm3, frame+424
    movq %mm4, frame+432
    movq %mm5, frame+440
    movq %mm6, frame+448
    movq %mm7, frame+456
    fninit
    ldmxcsr standard
    pop %r15; pop %r14; pop %r13; pop %r12; pop %rbp; pop %rbx
    ret
)");
constexpr bool WIDE = true;
#else
asm(R"(
.text
.globl enterFrame, leaveFrame
enterFrame:
    push %ebx; push %ebp; push %esi; push %edi
    mov %esp, outside
    ldmxcsr frame+464
    movups frame+144, %xmm0
    movups frame+160, %xmm1
    movups frame+176, %xmm2
    movups frame+192, %xmm3
    movups frame+208, %xmm4
    movups frame+224, %xmm5
    movups frame+240, %xmm6
    movups frame+256, %xmm7
    vinsertf128 $1, frame+476, %ymm0, %ymm0
    vinsertf128 $1, frame+492, %ymm1, %ymm1
    vinsertf128 $1, frame+508, %ymm2, %ymm2
    vinsertf128 $1, frame+524, %ymm3, %ymm3
    vinsertf128 $1, frame+540, %ymm4, %ymm4
    vinsertf128 $1, frame+556, %ymm5, %ymm5
    vinsertf128 $1, frame+572, %ymm6, %ymm6
    vinsertf128 $1, frame+588, %ymm7, %ymm7
    movq frame+400, %mm0
    movq frame+408, %mm1
    movq frame+416, %mm2
    movq frame+424, %mm3
    movq frame+432, %mm4
    movq frame+440, %mm5
    movq frame+448, %mm6
    movq frame+456, %mm7
    cmpl $0, frame+468
    je 1f
    fninit
    fldcw frame+472
1:
    pushl frame+128
    popfl
    mov frame+0, %eax; mov frame+8, %ecx; mov frame+16, %edx; mov frame+24, %ebx
    mov frame+40, %ebp; mov frame+48, %esi; mov frame+56, %edi
    mov frame+32, %esp
    jmp *frame+136
leaveFrame:
    mov %eax, frame+0; mov %ecx, frame+8; mov %edx, frame+16; mov %ebx, frame+24
    mov %esp, frame+32; mov %ebp, frame+40; mov %esi, frame+48; mov %edi, frame+56
    mov outside, %esp
    pushfl
    popl frame+128
    cld
    movups %xmm0, frame+144
    movups %xmm1, frame+160
    movups %xmm2, frame+176
    movups %xmm3, frame+192
    movups %xmm4, frame+208
    movups %xmm5, frame+224
    movups %xmm6, frame+240
    movups %xmm7, frame+256
    vextractf128 $1, %ymm0, frame+476
    vextractf128 $1, %ymm1, frame+492
    vextractf128 $1, %ymm2, frame+508
    vextractf128 $1, %ymm3, frame+524
    vextractf128 $1, %ymm4, frame+540
    vextractf128 $1, %ymm5, frame+556
    vextractf128 $1, %ymm6, frame+572
    vextractf128 $1, %ymm7, frame+588
    vzeroupper
    movq %mm0, frame+400
    movq %mm1, frame+408
    movq %mm2, frame+416
    movq %mm3, frame+424
    movq %mm4, frame+432
    movq %mm5, frame+440
    movq %mm6, frame+448
    movq %mm7, frame+456
    fninit
    ldmxcsr standard
    pop %edi; pop %esi; pop %ebp; pop %ebx
    ret
)");
constexpr bool WIDE = false;
#endif

using namespace test;

static_assert(offsetof(Frame, upper) == 476);

int main(int count, char** arguments) {
    if (count != 4) return 2;
    const uint32_t cases = uint32_t(atoi(arguments[1]));
    if (!mapMemory()) return 2;
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma") || !__builtin_cpu_supports("bmi2") || !__builtin_cpu_supports("aes") ||
        !__builtin_cpu_supports("pclmul")) {
        printf("This processor cannot tell what is right for all that there is.\n");
        return 2;
    }
    FILE* out = fopen(arguments[3], "wb");
    if (!out) return 2;

    Maker maker(SEED, WIDE);
    for (uint32_t n = 0; n < cases; n++) {
        const Case c = maker.make();
        auto* code = reinterpret_cast<uint8_t*>(uintptr_t(CODE));
        memcpy(code, c.code.data(), c.code.size());
        code += c.code.size();
        // On to the end, without touching a register or a flag.
        if (WIDE) {
            const uint64_t to = uint64_t(uintptr_t(leaveFrame));
            const uint8_t jump[] = {0xFF, 0x25, 0, 0, 0, 0};
            memcpy(code, jump, 6);
            memcpy(code + 6, &to, 8);
        } else {
            const int32_t distance = int32_t(uint32_t(uintptr_t(leaveFrame)) - uint32_t(uintptr_t(code)) - 5);
            *code = 0xE9;
            memcpy(code + 1, &distance, 4);
        }
        fillData(c);
        memcpy(frame.gpr, c.gpr, sizeof(frame.gpr));
        frame.flags = c.flags;
        frame.entry = CODE;
        memcpy(frame.vector, c.vector, sizeof(frame.vector));
        memcpy(frame.media, c.mediaValue, sizeof(frame.media));
        memcpy(frame.upper, c.upper, sizeof(frame.upper));
        frame.control = c.control;
        frame.fractions87 = !c.media;
        frame.control87 = 0x27F;
        if (c.known) enterFrame();
        Result r{};
        memcpy(r.gpr, frame.gpr, sizeof(r.gpr));
        r.flags = frame.flags;
        r.memory = sumData(c.lane);
        fwrite(&r, sizeof(r), 1, out);
        if (!c.vectors) continue;
        VectorResult v;
        memcpy(v.vector, frame.vector, sizeof(v.vector));
        memcpy(v.media, frame.media, sizeof(v.media));
        memcpy(v.upper, frame.upper, sizeof(v.upper));
        fwrite(&v, sizeof(v), 1, out);
    }

    if (!loadProgram(arguments[2])) return 2;
    for (uint32_t which = 0; which < PROGRAMS; which++) {
        memset(&frame, 0, sizeof(frame));
        uint64_t stack = PROGRAM_STACK;
        frame.gpr[7] = which;
        if (!WIDE) {
            *reinterpret_cast<uint32_t*>(uintptr_t(stack -= 4)) = which;
            *reinterpret_cast<uint32_t*>(uintptr_t(stack -= 4)) = uint32_t(uintptr_t(leaveFrame));
        } else {
            *reinterpret_cast<uint64_t*>(uintptr_t(stack -= 8)) = uint64_t(uintptr_t(leaveFrame));
        }
        frame.gpr[4] = stack;
        frame.control = standard;
        frame.fractions87 = 1;
        frame.control87 = 0x27F;
        frame.flags = 2;
        frame.entry = CODE;
        const auto start = std::chrono::steady_clock::now();
        enterFrame();
        const double spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        const uint32_t result = uint32_t(frame.gpr[0]);
        printf("program %u: %08x, %.2f ms\n", which, result, spent);
        fwrite(&result, sizeof(result), 1, out);
    }
    return fclose(out) ? 2 : 0;
}
