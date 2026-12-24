// Runs the test pieces and programs on a real x86 processor and writes down what comes out.
// Usage: right CASES PROGRAM RESULTS
#include <sys/mman.h>

#include <chrono>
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
} frame;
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
    pop %edi; pop %esi; pop %ebp; pop %ebx
    ret
)");
constexpr bool WIDE = false;
#endif

using namespace test;

int main(int count, char** arguments) {
    if (count != 4) return 2;
    const uint32_t cases = uint32_t(atoi(arguments[1]));
    if (!mapMemory()) return 2;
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
        fillData(c.seed);
        memcpy(frame.gpr, c.gpr, sizeof(frame.gpr));
        frame.flags = c.flags;
        frame.entry = CODE;
        if (c.known) enterFrame();
        Result r{};
        memcpy(r.gpr, frame.gpr, sizeof(r.gpr));
        r.flags = frame.flags;
        r.memory = sumData();
        fwrite(&r, sizeof(r), 1, out);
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
