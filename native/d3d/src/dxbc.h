// Reads compiled Direct3D shaders: the container with its signatures, and the instruction stream.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gd {

enum class Stage : uint8_t { Vertex, Pixel, Geometry, Hull, Domain, Compute };
constexpr uint32_t STAGES = 6;

// Numbers of instructions, as the token stream has them.
enum Op : uint16_t {
    OP_ADD, OP_AND, OP_BREAK, OP_BREAKC, OP_CALL, OP_CALLC, OP_CASE, OP_CONTINUE, OP_CONTINUEC, OP_CUT, OP_DEFAULT,
    OP_DERIV_RTX, OP_DERIV_RTY, OP_DISCARD, OP_DIV, OP_DP2, OP_DP3, OP_DP4, OP_ELSE, OP_EMIT, OP_EMITTHENCUT, OP_ENDIF,
    OP_ENDLOOP, OP_ENDSWITCH, OP_EQ, OP_EXP, OP_FRC, OP_FTOI, OP_FTOU, OP_GE, OP_IADD, OP_IF, OP_IEQ, OP_IGE, OP_ILT,
    OP_IMAD, OP_IMAX, OP_IMIN, OP_IMUL, OP_INE, OP_INEG, OP_ISHL, OP_ISHR, OP_ITOF, OP_LABEL, OP_LD, OP_LD_MS, OP_LOG,
    OP_LOOP, OP_LT, OP_MAD, OP_MIN, OP_MAX, OP_CUSTOMDATA, OP_MOV, OP_MOVC, OP_MUL, OP_NE, OP_NOP, OP_NOT, OP_OR,
    OP_RESINFO, OP_RET, OP_RETC, OP_ROUND_NE, OP_ROUND_NI, OP_ROUND_PI, OP_ROUND_Z, OP_RSQ, OP_SAMPLE, OP_SAMPLE_C,
    OP_SAMPLE_C_LZ, OP_SAMPLE_L, OP_SAMPLE_D, OP_SAMPLE_B, OP_SQRT, OP_SWITCH, OP_SINCOS, OP_UDIV, OP_ULT, OP_UGE,
    OP_UMUL, OP_UMAD, OP_UMAX, OP_UMIN, OP_USHR, OP_UTOF, OP_XOR, OP_DCL_RESOURCE, OP_DCL_CONSTANT_BUFFER, OP_DCL_SAMPLER,
    OP_DCL_INDEX_RANGE, OP_DCL_GS_OUTPUT_TOPOLOGY, OP_DCL_GS_INPUT_PRIMITIVE, OP_DCL_MAX_OUTPUT_VERTEX_COUNT, OP_DCL_INPUT,
    OP_DCL_INPUT_SGV, OP_DCL_INPUT_SIV, OP_DCL_INPUT_PS, OP_DCL_INPUT_PS_SGV, OP_DCL_INPUT_PS_SIV, OP_DCL_OUTPUT,
    OP_DCL_OUTPUT_SGV, OP_DCL_OUTPUT_SIV, OP_DCL_TEMPS, OP_DCL_INDEXABLE_TEMP, OP_DCL_GLOBAL_FLAGS, OP_RESERVED0, OP_LOD,
    OP_GATHER4, OP_SAMPLE_POS, OP_SAMPLE_INFO, OP_RESERVED1, OP_HS_DECLS, OP_HS_CONTROL_POINT_PHASE, OP_HS_FORK_PHASE,
    OP_HS_JOIN_PHASE, OP_EMIT_STREAM, OP_CUT_STREAM, OP_EMITTHENCUT_STREAM, OP_INTERFACE_CALL, OP_BUFINFO,
    OP_DERIV_RTX_COARSE, OP_DERIV_RTX_FINE, OP_DERIV_RTY_COARSE, OP_DERIV_RTY_FINE, OP_GATHER4_C, OP_GATHER4_PO,
    OP_GATHER4_PO_C, OP_RCP, OP_F32TOF16, OP_F16TOF32, OP_UADDC, OP_USUBB, OP_COUNTBITS, OP_FIRSTBIT_HI, OP_FIRSTBIT_LO,
    OP_FIRSTBIT_SHI, OP_UBFE, OP_IBFE, OP_BFI, OP_BFREV, OP_SWAPC, OP_DCL_STREAM, OP_DCL_FUNCTION_BODY,
    OP_DCL_FUNCTION_TABLE, OP_DCL_INTERFACE, OP_DCL_INPUT_CONTROL_POINT_COUNT, OP_DCL_OUTPUT_CONTROL_POINT_COUNT,
    OP_DCL_TESS_DOMAIN, OP_DCL_TESS_PARTITIONING, OP_DCL_TESS_OUTPUT_PRIMITIVE, OP_DCL_HS_MAX_TESSFACTOR,
    OP_DCL_HS_FORK_INSTANCES, OP_DCL_HS_JOIN_INSTANCES, OP_DCL_THREAD_GROUP, OP_DCL_UAV_TYPED, OP_DCL_UAV_RAW,
    OP_DCL_UAV_STRUCTURED, OP_DCL_TGSM_RAW, OP_DCL_TGSM_STRUCTURED, OP_DCL_RESOURCE_RAW, OP_DCL_RESOURCE_STRUCTURED,
    OP_LD_UAV_TYPED, OP_STORE_UAV_TYPED, OP_LD_RAW, OP_STORE_RAW, OP_LD_STRUCTURED, OP_STORE_STRUCTURED, OP_ATOMIC_AND,
    OP_ATOMIC_OR, OP_ATOMIC_XOR, OP_ATOMIC_CMP_STORE, OP_ATOMIC_IADD, OP_ATOMIC_IMAX, OP_ATOMIC_IMIN, OP_ATOMIC_UMAX,
    OP_ATOMIC_UMIN, OP_IMM_ATOMIC_ALLOC, OP_IMM_ATOMIC_CONSUME, OP_IMM_ATOMIC_IADD, OP_IMM_ATOMIC_AND, OP_IMM_ATOMIC_OR,
    OP_IMM_ATOMIC_XOR, OP_IMM_ATOMIC_EXCH, OP_IMM_ATOMIC_CMP_EXCH, OP_IMM_ATOMIC_IMAX, OP_IMM_ATOMIC_IMIN,
    OP_IMM_ATOMIC_UMAX, OP_IMM_ATOMIC_UMIN, OP_SYNC, OP_DADD, OP_DMAX, OP_DMIN, OP_DMUL, OP_DEQ, OP_DGE, OP_DLT, OP_DNE,
    OP_DMOV, OP_DMOVC, OP_DTOF, OP_FTOD, OP_EVAL_SNAPPED, OP_EVAL_SAMPLE_INDEX, OP_EVAL_CENTROID, OP_DCL_GS_INSTANCE_COUNT,
    // Of Direct3D 11.1.
    OP_ABORT, OP_DEBUG_BREAK, OP_RESERVED2, OP_DDIV, OP_DFMA, OP_DRCP, OP_MSAD, OP_DTOI, OP_DTOU, OP_ITOD, OP_UTOD,
    OP_COUNT,
};
static_assert(OP_XOR == 87 && OP_LOD == 108 && OP_SYNC == 190 && OP_DCL_GS_INSTANCE_COUNT == 206 && OP_DDIV == 210 && OP_UTOD == 217);

enum OperandType : uint8_t {
    REG_TEMP, REG_INPUT, REG_OUTPUT, REG_INDEXABLE_TEMP, REG_IMM32, REG_IMM64, REG_SAMPLER, REG_RESOURCE, REG_CONSTANT_BUFFER,
    REG_IMMEDIATE_CONSTANT_BUFFER, REG_LABEL, REG_PRIMITIVE_ID, REG_DEPTH, REG_NULL, REG_RASTERIZER, REG_COVERAGE, REG_STREAM,
    REG_FUNCTION_BODY, REG_FUNCTION_TABLE, REG_INTERFACE, REG_FUNCTION_INPUT, REG_FUNCTION_OUTPUT, REG_CONTROL_POINT_ID,
    REG_FORK_INSTANCE_ID, REG_JOIN_INSTANCE_ID, REG_INPUT_CONTROL_POINT, REG_OUTPUT_CONTROL_POINT, REG_PATCH_CONSTANT,
    REG_DOMAIN_POINT, REG_THIS, REG_UAV, REG_TGSM, REG_THREAD_ID, REG_THREAD_GROUP_ID, REG_THREAD_ID_IN_GROUP,
    REG_INPUT_COVERAGE, REG_THREAD_INDEX, REG_GS_INSTANCE_ID, REG_DEPTH_GE, REG_DEPTH_LE, REG_CYCLE_COUNTER, REG_STENCIL_REF,
    REG_INNER_COVERAGE,
};
static_assert(REG_STENCIL_REF == 41 && REG_UAV == 30);

enum SystemValue : uint8_t {
    SV_NONE, SV_POSITION, SV_CLIP_DISTANCE, SV_CULL_DISTANCE, SV_LAYER, SV_VIEWPORT, SV_VERTEX_ID, SV_PRIMITIVE_ID,
    SV_INSTANCE_ID, SV_FRONT_FACE, SV_SAMPLE_INDEX, SV_QUAD_U0, SV_QUAD_V0, SV_QUAD_U1, SV_QUAD_V1, SV_QUAD_INSIDE_U,
    SV_QUAD_INSIDE_V, SV_TRI_U0, SV_TRI_V0, SV_TRI_W0, SV_TRI_INSIDE, SV_LINE_DETAIL, SV_LINE_DENSITY,
};

enum Dim : uint8_t {
    DIM_UNKNOWN, DIM_BUFFER, DIM_1D, DIM_2D, DIM_2DMS, DIM_3D, DIM_CUBE, DIM_1D_ARRAY, DIM_2D_ARRAY, DIM_2DMS_ARRAY,
    DIM_CUBE_ARRAY, DIM_RAW, DIM_STRUCTURED,
};

struct Operand;

struct OperandIndex {
    uint32_t base = 0;
    std::shared_ptr<Operand> relative;
};

struct Operand {
    OperandType type = REG_NULL;
    uint8_t components = 0;  // 0, 1 or 4
    bool swizzled = false;   // reads by swizzle, rather than writes by mask
    uint8_t mask = 0;
    uint8_t swizzle[4] = {0, 1, 2, 3};
    uint8_t dims = 0;
    bool negate = false, absolute = false;
    uint32_t imm[4] = {};
    OperandIndex index[3];
};

struct Instruction {
    Op op = OP_NOP;
    uint32_t control = 0;  // the whole first token
    int8_t offset[3] = {};
    const uint32_t* tokens = nullptr;  // the first token
    uint32_t length = 0;
    std::vector<Operand> operands;
    uint32_t extra = 0;  // the token that follows the operands of most declarations
    uint32_t extra2 = 0;

    bool saturate() const { return control >> 13 & 1; }
    bool testNonZero() const { return control >> 18 & 1; }
};

struct SignatureElement {
    std::string name;
    uint32_t index = 0;
    uint32_t systemValue = 0;
    uint32_t componentType = 0;  // 1 uint, 2 int, 3 float
    uint32_t reg = 0;
    uint8_t mask = 0;
    uint8_t used = 0;
    uint8_t stream = 0;
};

struct Dxbc {
    Stage stage = Stage::Vertex;
    uint32_t major = 0, minor = 0;
    std::vector<SignatureElement> inputs, outputs, patch;
    std::vector<Instruction> code;

    bool parse(const void* data, size_t size);
    // Only the input signature, as an input layout needs it.
    bool parseInputs(const void* data, size_t size);

private:
    std::vector<uint32_t> tokens_;
    bool chunks(const void* data, size_t size, bool withCode);
    bool instructions(const uint32_t* tokens, uint32_t count);
};

// The checksum of a container, which tells one shader from another.
struct ShaderKey {
    uint64_t lo = 0, hi = 0;
    bool operator==(const ShaderKey&) const = default;
    explicit operator bool() const { return lo || hi; }
};
ShaderKey hashBytes(const void* data, size_t size);

}  // namespace gd
