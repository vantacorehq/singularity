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
    sg_native_fn function;
};

extern uint8_t *sg_emit_endbr64(uint8_t *dst);
extern uint8_t *sg_emit_mov_rax_imm64(uint8_t *dst, uint64_t value);
extern uint8_t *sg_emit_push_rax(uint8_t *dst);
extern uint8_t *sg_emit_pop_rax(uint8_t *dst);
extern uint8_t *sg_emit_pop_r10(uint8_t *dst);
extern uint8_t *sg_emit_mov_rax_rdi(uint8_t *dst);
extern uint8_t *sg_emit_mov_rax_rsi(uint8_t *dst);
extern uint8_t *sg_emit_add_rax_r10(uint8_t *dst);
extern uint8_t *sg_emit_sub_rax_r10(uint8_t *dst);
extern uint8_t *sg_emit_imul_rax_r10(uint8_t *dst);
extern uint8_t *sg_emit_xor_rax_r10(uint8_t *dst);
extern uint8_t *sg_emit_and_rax_r10(uint8_t *dst);
extern uint8_t *sg_emit_or_rax_r10(uint8_t *dst);
extern uint8_t *sg_emit_mov_rcx_r10(uint8_t *dst);
extern uint8_t *sg_emit_shl_rax_cl(uint8_t *dst);
extern uint8_t *sg_emit_shr_rax_cl(uint8_t *dst);
extern uint8_t *sg_emit_cmp_rax_r10(uint8_t *dst);
extern uint8_t *sg_emit_sete_al(uint8_t *dst);
extern uint8_t *sg_emit_setb_al(uint8_t *dst);
extern uint8_t *sg_emit_movzx_rax_al(uint8_t *dst);
extern uint8_t *sg_emit_neg_rax(uint8_t *dst);
extern uint8_t *sg_emit_not_rax(uint8_t *dst);
extern uint8_t *sg_emit_ret(uint8_t *dst);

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
           opcode == SG_ULT;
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
        default:     return 0;
    }
}

static int is_right_identity(uint8_t opcode, uint64_t value) {
    return ((opcode == SG_ADD || opcode == SG_SUB ||
             opcode == SG_XOR || opcode == SG_OR) && value == 0) ||
           (opcode == SG_MUL && value == 1) ||
           ((opcode == SG_AND) && value == UINT64_MAX) ||
           ((opcode == SG_SHL || opcode == SG_SHR) && value == 0);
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
                   current.opcode == SG_SHL || current.opcode == SG_SHR) &&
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
                    current.opcode == SG_ULT || current.opcode == SG_EQ) {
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

static uint8_t *emit_instruction(uint8_t *cursor,
                                const sg_instruction *instruction) {
    switch (instruction->opcode) {
        case SG_PUSH_IMM:
            cursor = sg_emit_mov_rax_imm64(cursor, instruction->immediate);
            return sg_emit_push_rax(cursor);
        case SG_ARG0:
            cursor = sg_emit_mov_rax_rdi(cursor);
            return sg_emit_push_rax(cursor);
        case SG_ARG1:
            cursor = sg_emit_mov_rax_rsi(cursor);
            return sg_emit_push_rax(cursor);
        case SG_ADD:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_add_rax_r10(cursor);
            return sg_emit_push_rax(cursor);
        case SG_SUB:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_sub_rax_r10(cursor);
            return sg_emit_push_rax(cursor);
        case SG_MUL:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_imul_rax_r10(cursor);
            return sg_emit_push_rax(cursor);
        case SG_XOR:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_xor_rax_r10(cursor);
            return sg_emit_push_rax(cursor);
        case SG_AND:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_and_rax_r10(cursor);
            return sg_emit_push_rax(cursor);
        case SG_OR:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_or_rax_r10(cursor);
            return sg_emit_push_rax(cursor);
        case SG_SHL:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_mov_rcx_r10(cursor);
            cursor = sg_emit_shl_rax_cl(cursor);
            return sg_emit_push_rax(cursor);
        case SG_SHR:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_mov_rcx_r10(cursor);
            cursor = sg_emit_shr_rax_cl(cursor);
            return sg_emit_push_rax(cursor);
        case SG_EQ:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_cmp_rax_r10(cursor);
            cursor = sg_emit_sete_al(cursor);
            cursor = sg_emit_movzx_rax_al(cursor);
            return sg_emit_push_rax(cursor);
        case SG_ULT:
            cursor = sg_emit_pop_r10(cursor);
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_cmp_rax_r10(cursor);
            cursor = sg_emit_setb_al(cursor);
            cursor = sg_emit_movzx_rax_al(cursor);
            return sg_emit_push_rax(cursor);
        case SG_NEG:
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_neg_rax(cursor);
            return sg_emit_push_rax(cursor);
        case SG_NOT:
            cursor = sg_emit_pop_rax(cursor);
            cursor = sg_emit_not_rax(cursor);
            return sg_emit_push_rax(cursor);
        case SG_RET:
            cursor = sg_emit_pop_rax(cursor);
            return sg_emit_ret(cursor);
        default:
            return cursor;
    }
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

    /* Worst case is 11 bytes per IR instruction; 16 leaves bounded headroom. */
    capacity = optimized_count * 16u + 16u;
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

    cursor = sg_emit_endbr64((uint8_t *)mapping);
    for (size_t i = 0; i < optimized_count; ++i) {
        /*
         * Encode each IR operation into bounded scratch storage first. The
         * executable mapping is updated only after the complete instruction
         * has been measured and its destination range has been checked.
         */
        uint8_t encoded[16];
        uint8_t *encoded_end = emit_instruction(encoded, &optimized[i]);
        const size_t encoded_size = (size_t)(encoded_end - encoded);
        const size_t emitted_size = (size_t)(cursor - (uint8_t *)mapping);

        if (encoded_size > sizeof(encoded) || emitted_size > capacity ||
            encoded_size > capacity - emitted_size) {
            free(optimized);
            (void)munmap(mapping_base, mapping_size);
            set_error(error, SG_SYSTEM_ERROR, i,
                      "machine-code instruction exceeds reserved output bounds");
            return SG_SYSTEM_ERROR;
        }

        memcpy(cursor, encoded, encoded_size);
        cursor += encoded_size;
    }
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
