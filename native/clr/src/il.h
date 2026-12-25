// The instructions of C# programs (ECMA-335 III) and how long they are.
#pragma once
#include "base.h"

// Windows has a word of its own like one of the instructions.
#undef UNALIGNED

namespace clr::il {

enum : u16 {
    NOP = 0x00, BREAK, LDARG_0, LDARG_1, LDARG_2, LDARG_3, LDLOC_0, LDLOC_1, LDLOC_2, LDLOC_3, STLOC_0, STLOC_1, STLOC_2, STLOC_3, LDARG_S, LDARGA_S,
    STARG_S, LDLOC_S, LDLOCA_S, STLOC_S, LDNULL, LDC_I4_M1, LDC_I4_0, LDC_I4_8 = 0x1E, LDC_I4_S, LDC_I4, LDC_I8, LDC_R4, LDC_R8, DUP = 0x25, POP, JMP, CALL,
    CALLI, RET, BR_S, BRFALSE_S, BRTRUE_S, BEQ_S, BGE_S, BGT_S, BLE_S, BLT_S, BNE_UN_S, BGE_UN_S, BGT_UN_S, BLE_UN_S, BLT_UN_S, BR, BRFALSE, BRTRUE, BEQ, BGE,
    BGT, BLE, BLT, BNE_UN, BGE_UN, BGT_UN, BLE_UN, BLT_UN, SWITCH, LDIND_I1, LDIND_U1, LDIND_I2, LDIND_U2, LDIND_I4, LDIND_U4, LDIND_I8, LDIND_I, LDIND_R4,
    LDIND_R8, LDIND_REF, STIND_REF, STIND_I1, STIND_I2, STIND_I4, STIND_I8, STIND_R4, STIND_R8, ADD, SUB, MUL, DIV, DIV_UN, REM, REM_UN, AND, OR, XOR, SHL,
    SHR, SHR_UN, NEG, NOT, CONV_I1, CONV_I2, CONV_I4, CONV_I8, CONV_R4, CONV_R8, CONV_U4, CONV_U8, CALLVIRT, CPOBJ, LDOBJ, LDSTR, NEWOBJ, CASTCLASS,
    ISINST, CONV_R_UN, UNBOX = 0x79, THROW, LDFLD, LDFLDA, STFLD, LDSFLD, LDSFLDA, STSFLD, STOBJ, CONV_OVF_I1_UN, CONV_OVF_I2_UN, CONV_OVF_I4_UN,
    CONV_OVF_I8_UN, CONV_OVF_U1_UN, CONV_OVF_U2_UN, CONV_OVF_U4_UN, CONV_OVF_U8_UN, CONV_OVF_I_UN, CONV_OVF_U_UN, BOX, NEWARR, LDLEN, LDELEMA, LDELEM_I1,
    LDELEM_U1, LDELEM_I2, LDELEM_U2, LDELEM_I4, LDELEM_U4, LDELEM_I8, LDELEM_I, LDELEM_R4, LDELEM_R8, LDELEM_REF, STELEM_I, STELEM_I1, STELEM_I2, STELEM_I4,
    STELEM_I8, STELEM_R4, STELEM_R8, STELEM_REF, LDELEM, STELEM, UNBOX_ANY, CONV_OVF_I1 = 0xB3, CONV_OVF_U1, CONV_OVF_I2, CONV_OVF_U2, CONV_OVF_I4,
    CONV_OVF_U4, CONV_OVF_I8, CONV_OVF_U8, REFANYVAL = 0xC2, CKFINITE, MKREFANY = 0xC6, LDTOKEN = 0xD0, CONV_U2, CONV_U1, CONV_I, CONV_OVF_I, CONV_OVF_U,
    ADD_OVF, ADD_OVF_UN, MUL_OVF, MUL_OVF_UN, SUB_OVF, SUB_OVF_UN, ENDFINALLY, LEAVE, LEAVE_S, STIND_I, CONV_U,
    ARGLIST = 0x100, CEQ, CGT, CGT_UN, CLT, CLT_UN, LDFTN, LDVIRTFTN, LDARG = 0x109, LDARGA, STARG, LDLOC, LDLOCA, STLOC, LOCALLOC, ENDFILTER = 0x111,
    UNALIGNED, VOLATILE, TAIL, INITOBJ, CONSTRAINED, CPBLK, INITBLK, RETHROW = 0x11A, SIZEOF = 0x11C, REFANYTYPE, READONLY,
};

struct Instruction {
    u16 op;
    u32 at, next;
    i64 number;       // the operand; for branches where they go
    double real;
    const u8* table;  // of a switch: its count comes first
};

// Reads the instruction at a place; false when there is none.
inline bool read(const u8* code, u32 size, u32 at, Instruction& out) {
    if (at >= size) return false;
    out.at = at;
    out.op = code[at++];
    out.table = nullptr;
    out.number = 0;
    if (out.op == 0xFE) {
        if (at >= size) return false;
        out.op = u16(0x100 | code[at++]);
    }
    const auto number = [&](u32 bytes) -> i64 {
        i64 value = 0;
        if (at + bytes > size) { at = size + 1; return 0; }
        memcpy(&value, code + at, bytes);
        at += bytes;
        return bytes == 1 ? i64(i8(value)) : bytes == 2 ? i64(i16(value)) : bytes == 4 ? i64(i32(value)) : value;
    };
    const u16 op = out.op;
    if ((op >= LDARG_S && op <= STLOC_S) || op == UNALIGNED) out.number = u8(number(1));
    else if (op == 0x119) number(1);  // no.
    else if (op == LDC_I4_S) out.number = number(1);
    else if (op == LDC_I4) out.number = number(4);
    else if (op == LDC_I8) out.number = number(8);
    else if (op == LDC_R4) {
        const i32 bits = i32(number(4));
        float value;
        memcpy(&value, &bits, 4);
        out.real = double(value);
        out.number = i64(u32(bits));
    } else if (op == LDC_R8) {
        out.number = number(8);
        memcpy(&out.real, &out.number, 8);
    } else if ((op >= BR_S && op <= BLT_UN_S) || op == LEAVE_S) {
        const i64 by = number(1);
        out.number = at + by;
    } else if ((op >= BR && op <= BLT_UN) || op == LEAVE) {
        const i64 by = number(4);
        out.number = at + by;
    } else if (op == SWITCH) {
        out.table = code + at;
        const u32 count = u32(number(4));
        if (count > size || at + u64(count) * 4 > size) return false;
        at += count * 4;
    } else if (op >= LDARG && op <= STLOC) out.number = u16(number(2));
    else if (op == JMP || op == CALL || op == CALLI || (op >= CALLVIRT && op <= NEWOBJ) || op == CASTCLASS || op == ISINST || op == UNBOX ||
             (op >= LDFLD && op <= STOBJ) || op == BOX || op == NEWARR || op == LDELEMA || (op >= LDELEM && op <= UNBOX_ANY) || op == REFANYVAL || op == MKREFANY ||
             op == LDTOKEN || op == LDFTN || op == LDVIRTFTN || op == INITOBJ || op == CONSTRAINED || op == SIZEOF) out.number = i64(u32(number(4)));
    out.next = at;
    return at <= size;
}

} // namespace clr::il
