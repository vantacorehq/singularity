#define _GNU_SOURCE

#include "singularity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if !defined(__x86_64__) || !defined(__linux__)
#error "SINGULARITY currently requires Linux x86-64."
#endif

typedef uint64_t (*sg_native_fn)(uint64_t, uint64_t);

struct sg_jit {
    void *mapping_base;
    void *mapping;
    size_t mapping_size;
    size_t code_size;
    size_t spill_slots;
    sg_native_fn function;
};

static void set_error(sg_error *error, sg_status code, size_t index,
                      const char *message) {
    if (error == NULL) {
        return;
    }
    error->code = code;
    error->instruction_index = index;
    (void)snprintf(error->message, sizeof(error->message), "%s", message);
}

const char *sg_status_name(sg_status status) {
    switch (status) {
        case SG_OK: return "ok";
        case SG_INVALID_ARGUMENT: return "invalid argument";
        case SG_INVALID_PROGRAM: return "invalid program";
        case SG_PROGRAM_TOO_LARGE: return "program too large";
        case SG_OUT_OF_MEMORY: return "out of memory";
        case SG_SYSTEM_ERROR: return "system error";
        case SG_BUFFER_TOO_SMALL: return "buffer too small";
        default: return "unknown status";
    }
}

static int is_binary_opcode(uint8_t opcode) {
    return opcode == SG_ADD || opcode == SG_SUB || opcode == SG_MUL ||
           opcode == SG_XOR || opcode == SG_AND || opcode == SG_OR ||
           opcode == SG_SHL || opcode == SG_SHR || opcode == SG_EQ ||
           opcode == SG_ULT || opcode == SG_SLT ||
           opcode == SG_ROL || opcode == SG_ROR;
}

static uint64_t fold_binary(uint8_t opcode, uint64_t left, uint64_t right) {
    switch (opcode) {
        case SG_ADD: return left + right;
        case SG_SUB: return left - right;
        case SG_MUL: return left * right;
        case SG_XOR: return left ^ right;
        case SG_AND: return left & right;
        case SG_OR:  return left | right;
        case SG_SHL: return left << (right & 63u);
        case SG_SHR: return left >> (right & 63u);
        case SG_EQ:  return left == right ? 1u : 0u;
        case SG_ULT: return left < right ? 1u : 0u;
        case SG_SLT: return (left ^ UINT64_C(0x8000000000000000)) <
            (right ^ UINT64_C(0x8000000000000000)) ? 1u : 0u;
        case SG_ROL: {
            const unsigned count = (unsigned)(right & 63u);
            return (left << count) | (left >> ((64u - count) & 63u));
        }
        case SG_ROR: {
            const unsigned count = (unsigned)(right & 63u);
            return (left >> count) | (left << ((64u - count) & 63u));
        }
        default:     return 0;
    }
}

static int is_right_identity(uint8_t opcode, uint64_t value) {
    return ((opcode == SG_ADD || opcode == SG_SUB ||
             opcode == SG_XOR || opcode == SG_OR) && value == 0) ||
           (opcode == SG_MUL && value == 1) ||
           ((opcode == SG_AND) && value == UINT64_MAX) ||
           ((opcode == SG_SHL || opcode == SG_SHR ||
             opcode == SG_ROL || opcode == SG_ROR) && value == 0);
}

/*
 * Compare two already-optimized postfix subexpressions without inspecting
 * structure padding. Non-immediate instructions do not consume immediate.
 */
static int same_expression(const sg_instruction *instructions,
                           size_t left_start, size_t right_start,
                           size_t end) {
    const size_t left_length = right_start - left_start;
    const size_t right_length = end - right_start;

    if (left_length != right_length) {
        return 0;
    }
    for (size_t i = 0; i < left_length; ++i) {
        const sg_instruction left = instructions[left_start + i];
        const sg_instruction right = instructions[right_start + i];
        if (left.opcode != right.opcode) {
            return 0;
        }
        if (left.opcode == SG_PUSH_IMM &&
            left.immediate != right.immediate) {
            return 0;
        }
    }
    return 1;
}

/*
 * Postfix IR optimizer. Each live stack value owns an output interval, so
 * rewrites can remove complete expression trees instead of corrupting the
 * postfix stack when an operand contains more than one instruction.
 */
typedef struct sg_opt_value {
    size_t start;
    uint64_t constant;
    int is_constant;
} sg_opt_value;

static size_t optimize(const sg_instruction *input, size_t count,
                       sg_instruction *output) {
    sg_opt_value values[SG_MAX_STACK_DEPTH];
    size_t depth = 0;
    size_t used = 0;

    for (size_t i = 0; i < count; ++i) {
        const sg_instruction current = input[i];

        if (current.opcode == SG_PUSH_IMM ||
            current.opcode == SG_ARG0 || current.opcode == SG_ARG1) {
            output[used] = current;
            values[depth++] = (sg_opt_value){
                used, current.immediate, current.opcode == SG_PUSH_IMM
            };
            ++used;
            continue;
        }

        if (current.opcode == SG_NEG || current.opcode == SG_NOT) {
            sg_opt_value *value = &values[depth - 1u];
            if (value->is_constant) {
                value->constant = current.opcode == SG_NEG
                    ? UINT64_C(0) - value->constant : ~value->constant;
                output[value->start] = (sg_instruction){
                    SG_PUSH_IMM, value->constant
                };
                used = value->start + 1u;
            } else {
                output[used++] = current;
            }
            continue;
        }

        if (is_binary_opcode(current.opcode)) {
            const sg_opt_value left = values[depth - 2u];
            const sg_opt_value right = values[depth - 1u];
            const int right_identity = right.is_constant &&
                is_right_identity(current.opcode, right.constant);
            const int right_annihilator = right.is_constant &&
                (((current.opcode == SG_MUL || current.opcode == SG_AND) &&
                  right.constant == 0) ||
                 (current.opcode == SG_OR &&
                  right.constant == UINT64_MAX));
            const int left_identity = left.is_constant &&
                (((current.opcode == SG_ADD || current.opcode == SG_XOR ||
                   current.opcode == SG_OR) && left.constant == 0) ||
                 (current.opcode == SG_MUL && left.constant == 1) ||
                 (current.opcode == SG_AND && left.constant == UINT64_MAX));
            const int left_annihilator = left.is_constant &&
                (((current.opcode == SG_MUL || current.opcode == SG_AND ||
                   current.opcode == SG_SHL || current.opcode == SG_SHR ||
                   current.opcode == SG_ROL || current.opcode == SG_ROR) &&
                  left.constant == 0) ||
                 (current.opcode == SG_OR &&
                  left.constant == UINT64_MAX));

            if (left.is_constant && right.is_constant) {
                const uint64_t folded = fold_binary(
                    current.opcode, left.constant, right.constant);
                output[left.start] = (sg_instruction){ SG_PUSH_IMM, folded };
                used = left.start + 1u;
                --depth;
                values[depth - 1u] = (sg_opt_value){
                    left.start, folded, 1
                };
                continue;
            }

            if (same_expression(output, left.start, right.start, used)) {
                if (current.opcode == SG_AND || current.opcode == SG_OR) {
                    used = right.start;
                    --depth;
                    values[depth - 1u] = left;
                    continue;
                }
                if (current.opcode == SG_XOR || current.opcode == SG_SUB ||
                    current.opcode == SG_ULT || current.opcode == SG_SLT || current.opcode == SG_EQ) {
                    const uint64_t folded =
                        current.opcode == SG_EQ ? 1u : 0u;
                    output[left.start] =
                        (sg_instruction){ SG_PUSH_IMM, folded };
                    used = left.start + 1u;
                    --depth;
                    values[depth - 1u] = (sg_opt_value){
                        left.start, folded, 1
                    };
                    continue;
                }
            }

            if (right_identity) {
                used = right.start;
                --depth;
                continue;
            }

            if (right_annihilator || left_annihilator) {
                const uint64_t folded =
                    current.opcode == SG_OR ? UINT64_MAX : 0;
                output[left.start] = (sg_instruction){
                    SG_PUSH_IMM, folded
                };
                used = left.start + 1u;
                --depth;
                values[depth - 1u] = (sg_opt_value){
                    left.start, folded, 1
                };
                continue;
            }

            if (left_identity || (current.opcode == SG_SUB &&
                                  left.is_constant && left.constant == 0)) {
                const size_t right_length = used - right.start;
                memmove(&output[left.start], &output[right.start],
                        right_length * sizeof(*output));
                used = left.start + right_length;
                if (current.opcode == SG_SUB) {
                    output[used++] = (sg_instruction){ SG_NEG, 0 };
                }
                --depth;
                values[depth - 1u] = (sg_opt_value){
                    left.start, 0, 0
                };
                continue;
            }

            output[used++] = current;
            --depth;
            values[depth - 1u] = (sg_opt_value){ left.start, 0, 0 };
            continue;
        }

        output[used++] = current;
    }

    return used;
}

static sg_status validate(const sg_program *program, sg_error *error) {
    size_t depth = 0;
    int saw_return = 0;

    if (program == NULL || program->instructions == NULL ||
        program->count == 0) {
        set_error(error, SG_INVALID_ARGUMENT, 0,
                  "program and instruction array must be non-empty");
        return SG_INVALID_ARGUMENT;
    }
    if (program->count > SG_MAX_INSTRUCTIONS) {
        set_error(error, SG_PROGRAM_TOO_LARGE, program->count,
                  "instruction limit exceeded");
        return SG_PROGRAM_TOO_LARGE;
    }

    for (size_t i = 0; i < program->count; ++i) {
        const uint8_t opcode = program->instructions[i].opcode;

        if (saw_return) {
            set_error(error, SG_INVALID_PROGRAM, i,
                      "instructions after return are not permitted");
            return SG_INVALID_PROGRAM;
        }

        switch (opcode) {
            case SG_PUSH_IMM:
            case SG_ARG0:
            case SG_ARG1:
                if (depth == SG_MAX_STACK_DEPTH) {
                    set_error(error, SG_PROGRAM_TOO_LARGE, i,
                              "value stack limit exceeded");
                    return SG_PROGRAM_TOO_LARGE;
                }
                ++depth;
                break;

            case SG_ADD:
            case SG_SUB:
            case SG_MUL:
            case SG_XOR:
            case SG_AND:
            case SG_OR:
            case SG_SHL:
            case SG_SHR:
            case SG_EQ:
            case SG_ULT:
            case SG_SLT:
            case SG_ROL:
            case SG_ROR:
                if (depth < 2) {
                    set_error(error, SG_INVALID_PROGRAM, i,
                              "binary operation requires two stack values");
                    return SG_INVALID_PROGRAM;
                }
                --depth;
                break;

            case SG_NEG:
            case SG_NOT:
                if (depth < 1) {
                    set_error(error, SG_INVALID_PROGRAM, i,
                              "unary operation requires one stack value");
                    return SG_INVALID_PROGRAM;
                }
                break;

            case SG_RET:
                if (depth != 1 || i + 1 != program->count) {
                    set_error(error, SG_INVALID_PROGRAM, i,
                              "return must be final and consume one value");
                    return SG_INVALID_PROGRAM;
                }
                depth = 0;
                saw_return = 1;
                break;

            default:
                set_error(error, SG_INVALID_PROGRAM, i,
                          "unknown instruction opcode");
                return SG_INVALID_PROGRAM;
        }
    }

    if (!saw_return) {
        set_error(error, SG_INVALID_PROGRAM, program->count,
                  "program has no return instruction");
        return SG_INVALID_PROGRAM;
    }

    return SG_OK;
}


#define SG_ALLOCATABLE_REGISTERS 6u
#define SG_SPILL_FRAME_BYTES (SG_MAX_STACK_DEPTH * sizeof(uint64_t))

/* The generated function makes no calls; preserve the ABI's 16-byte frame
 * granularity so any future call-emitting backend change must be explicit. */
_Static_assert((SG_SPILL_FRAME_BYTES % 16u) == 0u,
               "JIT spill frame must preserve 16-byte stack alignment");
_Static_assert(SG_SPILL_FRAME_BYTES <= UINT32_MAX,
               "JIT spill frame must fit the emitted imm32 stack adjustment");

typedef struct sg_code_buffer {
    uint8_t *bytes;
    size_t capacity;
    size_t used;
} sg_code_buffer;

typedef struct sg_value_location {
    int reg;
    size_t spill_slot;
} sg_value_location;

/* RAX, RDX, R8, R9, R10 and R11. RCX is reserved for variable shifts. */
static const unsigned sg_registers[SG_ALLOCATABLE_REGISTERS] = {
    0u, 2u, 8u, 9u, 10u, 11u
};

static int code_u8(sg_code_buffer *code, uint8_t value) {
    if (code->used >= code->capacity) return 0;
    code->bytes[code->used++] = value;
    return 1;
}

static int code_u32(sg_code_buffer *code, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        if (!code_u8(code, (uint8_t)(value >> (i * 8u)))) return 0;
    }
    return 1;
}

static int code_u64(sg_code_buffer *code, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) {
        if (!code_u8(code, (uint8_t)(value >> (i * 8u)))) return 0;
    }
    return 1;
}

static int emit_mov_imm64(sg_code_buffer *code, unsigned destination,
                          uint64_t value) {
    const uint8_t rex = (uint8_t)(0x48u | (destination >= 8u ? 1u : 0u));
    return code_u8(code, rex) &&
           code_u8(code, (uint8_t)(0xB8u + (destination & 7u))) &&
           code_u64(code, value);
}

/* Encode MOV r64, r64 (destination <- source). */
static int emit_mov_reg(sg_code_buffer *code, unsigned destination,
                        unsigned source) {
    const uint8_t rex = (uint8_t)(0x48u |
        (source >= 8u ? 4u : 0u) | (destination >= 8u ? 1u : 0u));
    const uint8_t modrm = (uint8_t)(0xC0u |
        ((source & 7u) << 3u) | (destination & 7u));
    return code_u8(code, rex) && code_u8(code, 0x89u) &&
           code_u8(code, modrm);
}

/* Encode MOV [RSP + disp32], reg or MOV reg, [RSP + disp32]. */
static int emit_spill_access(sg_code_buffer *code, unsigned reg,
                             size_t slot, int load) {
    const uint32_t displacement = (uint32_t)(slot * sizeof(uint64_t));
    const uint8_t rex = (uint8_t)(0x48u | (reg >= 8u ? 4u : 0u));
    return code_u8(code, rex) &&
           code_u8(code, load ? 0x8Bu : 0x89u) &&
           code_u8(code, (uint8_t)(0x84u | ((reg & 7u) << 3u))) &&
           code_u8(code, 0x24u) && code_u32(code, displacement);
}

static int emit_binary_reg(sg_code_buffer *code, uint8_t opcode,
                           unsigned destination, unsigned source) {
    uint8_t rex = (uint8_t)(0x48u |
        (source >= 8u ? 4u : 0u) | (destination >= 8u ? 1u : 0u));
    uint8_t operation = 0;
    switch (opcode) {
        case SG_ADD: operation = 0x01u; break;
        case SG_SUB: operation = 0x29u; break;
        case SG_XOR: operation = 0x31u; break;
        case SG_AND: operation = 0x21u; break;
        case SG_OR:  operation = 0x09u; break;
        case SG_EQ:
        case SG_ULT:
        case SG_SLT: operation = 0x39u; break;
        case SG_MUL: {
            const uint8_t mul_rex = (uint8_t)(0x48u |
                (destination >= 8u ? 4u : 0u) | (source >= 8u ? 1u : 0u));
            return code_u8(code, mul_rex) && code_u8(code, 0x0Fu) &&
                code_u8(code, 0xAFu) &&
                code_u8(code, (uint8_t)(0xC0u |
                    ((destination & 7u) << 3u) | (source & 7u)));
        }
        default: return 0;
    }
    if (!code_u8(code, rex) || !code_u8(code, operation) ||
        !code_u8(code, (uint8_t)(0xC0u |
            ((source & 7u) << 3u) | (destination & 7u)))) return 0;

    if (opcode == SG_EQ || opcode == SG_ULT || opcode == SG_SLT) {
        const uint8_t condition = opcode == SG_EQ ? 0x94u :
            (opcode == SG_SLT ? 0x9Cu : 0x92u);
        const uint8_t byte_rex = (uint8_t)(0x40u |
            (destination >= 8u ? 1u : 0u));
        const uint8_t byte_modrm = (uint8_t)(0xC0u | (destination & 7u));
        const uint8_t wide_rex = (uint8_t)(0x48u |
            (destination >= 8u ? 5u : 0u));
        const uint8_t wide_modrm = (uint8_t)(0xC0u |
            ((destination & 7u) << 3u) | (destination & 7u));
        return code_u8(code, byte_rex) && code_u8(code, 0x0Fu) &&
            code_u8(code, condition) && code_u8(code, byte_modrm) &&
            code_u8(code, wide_rex) && code_u8(code, 0x0Fu) &&
            code_u8(code, 0xB6u) && code_u8(code, wide_modrm);
    }
    return 1;
}

static int emit_unary_reg(sg_code_buffer *code, uint8_t opcode,
                          unsigned reg) {
    const uint8_t rex = (uint8_t)(0x48u | (reg >= 8u ? 1u : 0u));
    const uint8_t extension = opcode == SG_NEG ? 3u : 2u;
    return code_u8(code, rex) && code_u8(code, 0xF7u) &&
        code_u8(code, (uint8_t)(0xC0u | (extension << 3u) | (reg & 7u)));
}

static int emit_shift_reg(sg_code_buffer *code, uint8_t opcode,
                          unsigned destination, unsigned count_reg) {
    if (!emit_mov_reg(code, 1u, count_reg)) return 0; /* RCX <- count */
    const uint8_t rex = (uint8_t)(0x48u |
        (destination >= 8u ? 1u : 0u));
    const uint8_t extension = opcode == SG_SHL ? 4u :
        (opcode == SG_SHR ? 5u : (opcode == SG_ROL ? 0u : 1u));
    return code_u8(code, rex) && code_u8(code, 0xD3u) &&
        code_u8(code, (uint8_t)(0xC0u |
            (extension << 3u) | (destination & 7u)));
}

static int find_free_register(const int used[SG_ALLOCATABLE_REGISTERS]) {
    for (size_t i = 0; i < SG_ALLOCATABLE_REGISTERS; ++i) {
        if (!used[i]) return (int)i;
    }
    return -1;
}

static int register_index(unsigned reg) {
    for (size_t i = 0; i < SG_ALLOCATABLE_REGISTERS; ++i) {
        if (sg_registers[i] == reg) return (int)i;
    }
    return -1;
}

static int spill_oldest(sg_code_buffer *code, sg_value_location *stack,
                        size_t depth,
                        int used[SG_ALLOCATABLE_REGISTERS],
                        size_t *spill_count, size_t *free_slots,
                        size_t *free_count) {
    for (size_t i = 0; i < depth; ++i) {
        if (stack[i].reg >= 0) {
            const unsigned reg = (unsigned)stack[i].reg;
            const int index = register_index(reg);
            size_t slot;
            if (index < 0) return 0;
            if (*free_count != 0) {
                slot = free_slots[--(*free_count)];
            } else {
                if (*spill_count >= SG_MAX_STACK_DEPTH) return 0;
                slot = (*spill_count)++;
            }
            if (!emit_spill_access(code, reg, slot, 0)) return 0;
            stack[i].spill_slot = slot;
            stack[i].reg = -1;
            used[index] = 0;
            return 1;
        }
    }
    return 0;
}

static int ensure_value_register(sg_code_buffer *code,
                                 sg_value_location *value,
                                 int used[SG_ALLOCATABLE_REGISTERS],
                                 size_t *free_slots, size_t *free_count) {
    if (value->reg >= 0) return 1;
    const int index = find_free_register(used);
    if (index < 0 ||
        !emit_spill_access(code, sg_registers[index], value->spill_slot, 1) ||
        *free_count >= SG_MAX_STACK_DEPTH) {
        return 0;
    }
    free_slots[(*free_count)++] = value->spill_slot;
    value->reg = (int)sg_registers[index];
    used[index] = 1;
    return 1;
}

/*
 * Stack-cache register allocator. The six newest live values remain in
 * caller-saved GPRs; older values are spilled to a bounded RSP-relative frame.
 * Operators execute directly on allocated registers and never use PUSH/POP.
 */
static int emit_register_program(const sg_instruction *instructions,
                                 size_t count, uint8_t *destination,
                                 size_t capacity, size_t *emitted, size_t *spill_slots_out) {
    sg_code_buffer code = { destination, capacity, 0 };
    sg_value_location stack[SG_MAX_STACK_DEPTH];
    int used[SG_ALLOCATABLE_REGISTERS] = { 0 };
    size_t depth = 0;
    size_t spill_count = 0;
    size_t free_spill_slots[SG_MAX_STACK_DEPTH];
    size_t free_spill_count = 0;

    /* ENDBR64 followed by a fixed, 16-byte-aligned spill frame. */
    if (!code_u8(&code, 0xF3u) || !code_u8(&code, 0x0Fu) ||
        !code_u8(&code, 0x1Eu) || !code_u8(&code, 0xFAu) ||
        !code_u8(&code, 0x48u) || !code_u8(&code, 0x81u) ||
        !code_u8(&code, 0xECu) ||
        !code_u32(&code, (uint32_t)SG_SPILL_FRAME_BYTES)) return 0;

    for (size_t i = 0; i < count; ++i) {
        const sg_instruction ins = instructions[i];

        if (ins.opcode == SG_PUSH_IMM || ins.opcode == SG_ARG0 ||
            ins.opcode == SG_ARG1) {
            int index = find_free_register(used);
            if (index < 0) {
                if (!spill_oldest(&code, stack, depth, used, &spill_count,
                                  free_spill_slots, &free_spill_count))
                    return 0;
                index = find_free_register(used);
            }
            if (index < 0) return 0;
            const unsigned reg = sg_registers[index];
            int ok = 0;
            if (ins.opcode == SG_PUSH_IMM) {
                ok = emit_mov_imm64(&code, reg, ins.immediate);
            } else {
                ok = emit_mov_reg(&code, reg,
                                  ins.opcode == SG_ARG0 ? 7u : 6u);
            }
            if (!ok) return 0;
            used[index] = 1;
            stack[depth++] = (sg_value_location){ (int)reg, 0 };
            continue;
        }

        if (ins.opcode == SG_NEG || ins.opcode == SG_NOT) {
            if (!ensure_value_register(&code, &stack[depth - 1u], used,
                                       free_spill_slots, &free_spill_count) ||
                !emit_unary_reg(&code, ins.opcode,
                                (unsigned)stack[depth - 1u].reg)) return 0;
            continue;
        }

        if (ins.opcode == SG_RET) {
            if (!ensure_value_register(&code, &stack[0], used,
                                       free_spill_slots, &free_spill_count)) return 0;
            if (!emit_mov_reg(&code, 0u, (unsigned)stack[0].reg) ||
                !code_u8(&code, 0x48u) || !code_u8(&code, 0x81u) ||
                !code_u8(&code, 0xC4u) ||
                !code_u32(&code, (uint32_t)SG_SPILL_FRAME_BYTES) ||
                !code_u8(&code, 0xC3u)) return 0;
            {
                const size_t frame_bytes =
                    (spill_count * sizeof(uint64_t) + 15u) & ~(size_t)15u;
                if (frame_bytes == 0u) {
                    memmove(code.bytes + 4u, code.bytes + 11u,
                            code.used - 11u);
                    code.used -= 7u;
                    memmove(code.bytes + code.used - 8u,
                            code.bytes + code.used - 1u, 1u);
                    code.used -= 7u;
                } else {
                    const uint32_t frame = (uint32_t)frame_bytes;
                    for (unsigned byte = 0; byte < 4; ++byte) {
                        code.bytes[7u + byte] = (uint8_t)(frame >> (byte * 8u));
                        code.bytes[code.used - 5u + byte] =
                            (uint8_t)(frame >> (byte * 8u));
                    }
                }
                *emitted = code.used;
                *spill_slots_out = spill_count;
            }
            return 1;
        }

        if (is_binary_opcode(ins.opcode)) {
            sg_value_location *left = &stack[depth - 2u];
            sg_value_location *right = &stack[depth - 1u];
            if (!ensure_value_register(&code, left, used,
                                       free_spill_slots, &free_spill_count) ||
                !ensure_value_register(&code, right, used,
                                       free_spill_slots, &free_spill_count)) return 0;

            const unsigned left_reg = (unsigned)left->reg;
            const unsigned right_reg = (unsigned)right->reg;
            int ok;
            if (ins.opcode == SG_SHL || ins.opcode == SG_SHR ||
                ins.opcode == SG_ROL || ins.opcode == SG_ROR) {
                ok = emit_shift_reg(&code, ins.opcode, left_reg, right_reg);
            } else {
                ok = emit_binary_reg(&code, ins.opcode, left_reg, right_reg);
            }
            if (!ok) return 0;
            const int right_index = register_index(right_reg);
            if (right_index < 0) return 0;
            used[right_index] = 0;
            --depth;
            continue;
        }
        return 0;
    }
    return 0;
}

sg_status sg_compile(const sg_program *program, sg_jit **out,
                     sg_error *error) {
    sg_instruction *optimized = NULL;
    sg_jit *jit = NULL;
    void *mapping_base = MAP_FAILED;
    void *mapping = MAP_FAILED;
    uint8_t *cursor;
    size_t optimized_count;
    size_t capacity;
    size_t emitted_size = 0;
    size_t spill_slots = 0;
    size_t code_mapping_size;
    size_t page_bytes;
    size_t guard_bytes;
    size_t mapping_size;
    sg_program optimized_program;
    long page_size;
    sg_status status;

    if (out == NULL) {
        set_error(error, SG_INVALID_ARGUMENT, 0, "output handle is required");
        return SG_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (error != NULL) {
        error->code = SG_OK;
        error->instruction_index = 0;
        error->message[0] = '\0';
    }

    status = validate(program, error);
    if (status != SG_OK) {
        return status;
    }

    optimized = calloc(program->count, sizeof(*optimized));
    if (optimized == NULL) {
        set_error(error, SG_OUT_OF_MEMORY, 0, "cannot allocate optimizer buffer");
        return SG_OUT_OF_MEMORY;
    }
    optimized_count = optimize(program->instructions, program->count, optimized);

    /* Revalidate compiler output before it can reach the machine-code emitter. */
    optimized_program = (sg_program){ optimized, optimized_count };
    status = validate(&optimized_program, error);
    if (status != SG_OK) {
        free(optimized);
        set_error(error, SG_SYSTEM_ERROR, 0,
                  "optimizer produced invalid intermediate representation");
        return SG_SYSTEM_ERROR;
    }

    /* Bound code growth before reserving writable pages. */
    if (optimized_count > (SIZE_MAX - 32u) / 32u) {
        free(optimized);
        set_error(error, SG_PROGRAM_TOO_LARGE, 0, "machine-code capacity overflow");
        return SG_PROGRAM_TOO_LARGE;
    }
    capacity = optimized_count * 32u + 32u;
    page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        free(optimized);
        set_error(error, SG_SYSTEM_ERROR, 0, "cannot determine memory page size");
        return SG_SYSTEM_ERROR;
    }
    page_bytes = (size_t)page_size;
    if (capacity > SIZE_MAX - (page_bytes - 1u) ||
        page_bytes > SIZE_MAX / 2u) {
        free(optimized);
        set_error(error, SG_PROGRAM_TOO_LARGE, 0,
                  "page-aligned code mapping size overflow");
        return SG_PROGRAM_TOO_LARGE;
    }
    code_mapping_size = ((capacity + page_bytes - 1u) / page_bytes) * page_bytes;
    guard_bytes = page_bytes * 2u;
    if (code_mapping_size > SIZE_MAX - guard_bytes) {
        free(optimized);
        set_error(error, SG_PROGRAM_TOO_LARGE, 0,
                  "guarded code mapping size overflow");
        return SG_PROGRAM_TOO_LARGE;
    }
    mapping_size = code_mapping_size + guard_bytes;

    /*
     * Keep one inaccessible page on either side of the code region. The
     * executable mapping is never writable and executable simultaneously.
     */
    mapping_base = mmap(NULL, mapping_size, PROT_NONE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping_base == MAP_FAILED) {
        free(optimized);
        set_error(error, SG_OUT_OF_MEMORY, 0, "mmap failed for guarded code buffer");
        return SG_OUT_OF_MEMORY;
    }
    mapping = (uint8_t *)mapping_base + page_bytes;
    if (mprotect(mapping, code_mapping_size, PROT_READ | PROT_WRITE) != 0) {
        (void)munmap(mapping_base, mapping_size);
        free(optimized);
        set_error(error, SG_SYSTEM_ERROR, 0, "mprotect failed for writable code buffer");
        return SG_SYSTEM_ERROR;
    }

    if (!emit_register_program(optimized, optimized_count,
                               (uint8_t *)mapping, capacity, &emitted_size, &spill_slots)) {
        free(optimized);
        (void)munmap(mapping_base, mapping_size);
        set_error(error, SG_SYSTEM_ERROR, 0,
                  "register allocation or machine-code emission failed");
        return SG_SYSTEM_ERROR;
    }
    cursor = (uint8_t *)mapping + emitted_size;
    free(optimized);

    __builtin___clear_cache((char *)mapping, (char *)cursor);
    if (mprotect(mapping, code_mapping_size, PROT_READ | PROT_EXEC) != 0) {
        (void)munmap(mapping_base, mapping_size);
        set_error(error, SG_SYSTEM_ERROR, 0, "mprotect failed for executable code");
        return SG_SYSTEM_ERROR;
    }

    jit = calloc(1, sizeof(*jit));
    if (jit == NULL) {
        (void)munmap(mapping_base, mapping_size);
        set_error(error, SG_OUT_OF_MEMORY, 0, "cannot allocate JIT handle");
        return SG_OUT_OF_MEMORY;
    }

    _Static_assert(sizeof(sg_native_fn) == sizeof(mapping),
                   "function and data pointers must have equal size");
    jit->mapping_base = mapping_base;
    jit->mapping = mapping;
    jit->mapping_size = mapping_size;
    jit->code_size = (size_t)(cursor - (uint8_t *)mapping);
    jit->spill_slots = spill_slots;
    memcpy(&jit->function, &mapping, sizeof(jit->function));
    *out = jit;
    return SG_OK;
}

sg_status sg_jit_call(const sg_jit *jit, uint64_t arg0, uint64_t arg1,
                      uint64_t *result) {
    if (jit == NULL || result == NULL || jit->function == NULL) {
        return SG_INVALID_ARGUMENT;
    }
    *result = jit->function(arg0, arg1);
    return SG_OK;
}

void sg_jit_destroy(sg_jit *jit) {
    if (jit == NULL) {
        return;
    }
    if (jit->mapping != NULL) {
        (void)munmap(jit->mapping_base, jit->mapping_size);
    }
    free(jit);
}

size_t sg_jit_code_size(const sg_jit *jit) {
    return jit == NULL ? 0u : jit->code_size;
}

sg_status sg_jit_copy_code(const sg_jit *jit, uint8_t *buffer,
                            size_t capacity, size_t *required_size) {
    if (required_size == NULL || jit == NULL || jit->mapping == NULL) {
        return SG_INVALID_ARGUMENT;
    }

    *required_size = jit->code_size;
    if (buffer == NULL && capacity == 0u) {
        return SG_OK;
    }
    if (buffer == NULL) {
        return SG_INVALID_ARGUMENT;
    }
    if (capacity < jit->code_size) {
        return SG_BUFFER_TOO_SMALL;
    }

    memcpy(buffer, jit->mapping, jit->code_size);
    return SG_OK;
}

size_t sg_jit_spill_slots(const sg_jit *jit) {
    return jit == NULL ? 0u : jit->spill_slots;
}
