#include "singularity.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)

static uint64_t reference(const sg_program *program, uint64_t arg0,
                          uint64_t arg1) {
    uint64_t stack[SG_MAX_STACK_DEPTH];
    size_t depth = 0;

    for (size_t i = 0; i < program->count; ++i) {
        const sg_instruction *ins = &program->instructions[i];
        uint64_t right;
        uint64_t left;

        switch (ins->opcode) {
            case SG_PUSH_IMM: stack[depth++] = ins->immediate; break;
            case SG_ARG0: stack[depth++] = arg0; break;
            case SG_ARG1: stack[depth++] = arg1; break;
            case SG_ADD:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left + right; break;
            case SG_SUB:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left - right; break;
            case SG_MUL:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left * right; break;
            case SG_XOR:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left ^ right; break;
            case SG_AND:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left & right; break;
            case SG_OR:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left | right; break;
            case SG_SHL:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left << (right & 63u); break;
            case SG_SHR:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left >> (right & 63u); break;
            case SG_EQ:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left == right ? 1u : 0u; break;
            case SG_ULT:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = left < right ? 1u : 0u; break;
            case SG_SLT:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = (left ^ UINT64_C(0x8000000000000000)) <
                    (right ^ UINT64_C(0x8000000000000000)) ? 1u : 0u; break;
            case SG_ROL: {
                right = stack[--depth]; left = stack[--depth];
                const unsigned count = (unsigned)(right & 63u);
                stack[depth++] = (left << count) |
                    (left >> ((64u - count) & 63u)); break;
            }
            case SG_ROR: {
                right = stack[--depth]; left = stack[--depth];
                const unsigned count = (unsigned)(right & 63u);
                stack[depth++] = (left >> count) |
                    (left << ((64u - count) & 63u)); break;
            }
            case SG_NEG:
                stack[depth - 1u] = 0u - stack[depth - 1u]; break;
            case SG_NOT:
                stack[depth - 1u] = ~stack[depth - 1u]; break;
            case SG_RET: return stack[0];
            default: abort();
        }
    }
    abort();
}

static int check_program(const sg_instruction *instructions, size_t count,
                         uint64_t a, uint64_t b) {
    const sg_program program = { instructions, count };
    sg_jit *jit = NULL;
    sg_error error;
    uint64_t actual = 0;
    const sg_status compiled = sg_compile(&program, &jit, &error);

    if (compiled != SG_OK) {
        fprintf(stderr, "compile failed at %zu: %s (%s)\n",
                error.instruction_index, error.message,
                sg_status_name(compiled));
        return 1;
    }

    if (sg_jit_call(jit, a, b, &actual) != SG_OK) {
        sg_jit_destroy(jit);
        return 1;
    }

    const uint64_t expected = reference(&program, a, b);
    if (actual != expected) {
        fprintf(stderr, "mismatch: got %" PRIu64 ", expected %" PRIu64
                        " for arg0=%" PRIu64 " arg1=%" PRIu64 "\n",
                actual, expected, a, b);
        for (size_t i = 0; i < count; ++i) {
            fprintf(stderr, "IR[%zu] = {%u, %" PRIu64 "}\n",
                    i, (unsigned)instructions[i].opcode,
                    instructions[i].immediate);
        }
        uint8_t machine_code[16384];
        size_t machine_size = 0;
        if (sg_jit_copy_code(jit, machine_code, sizeof(machine_code),
                             &machine_size) == SG_OK) {
            fprintf(stderr, "machine code (%zu bytes):", machine_size);
            for (size_t i = 0; i < machine_size; ++i)
                fprintf(stderr, " %02x", machine_code[i]);
            fputc('\n', stderr);
        }
        sg_jit_destroy(jit);
        return 1;
    }

    if (sg_jit_code_size(jit) == 0) {
        sg_jit_destroy(jit);
        return 1;
    }
    sg_jit_destroy(jit);
    return 0;
}

static uint64_t random_next(uint64_t *state) {
    *state ^= *state >> 12;
    *state ^= *state << 25;
    *state ^= *state >> 27;
    return *state * UINT64_C(2685821657736338717);
}

static int test_basic_arithmetic(void) {
    const sg_instruction program[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 }, { SG_MUL, 0 },
        { SG_PUSH_IMM, 17 }, { SG_ADD, 0 },
        { SG_PUSH_IMM, 0x55 }, { SG_XOR, 0 },
        { SG_RET, 0 }
    };
    CHECK(check_program(program, sizeof(program) / sizeof(program[0]),
                       1234567, 7654321) == 0);
    return 0;
}

static int test_unsigned_wraparound(void) {
    const sg_instruction program[] = {
        { SG_PUSH_IMM, UINT64_MAX }, { SG_PUSH_IMM, 1 },
        { SG_ADD, 0 }, { SG_RET, 0 }
    };
    CHECK(check_program(program, 4, 0, 0) == 0);
    return 0;
}

static int test_constant_folding(void) {
    const sg_instruction program[] = {
        { SG_PUSH_IMM, 7 }, { SG_PUSH_IMM, 9 },
        { SG_MUL, 0 }, { SG_PUSH_IMM, 4 },
        { SG_ADD, 0 }, { SG_RET, 0 }
    };
    const sg_program input = { program, 6 };
    sg_jit *jit = NULL;
    sg_error error;
    uint64_t result = 0;

    CHECK(sg_compile(&input, &jit, &error) == SG_OK);
    CHECK(sg_jit_code_size(jit) > 0u);
    CHECK(sg_jit_call(jit, 0, 0, &result) == SG_OK);
    CHECK(result == 67);
    sg_jit_destroy(jit);

    const sg_instruction signed_fold[] = {
        { SG_PUSH_IMM, UINT64_C(0x8000000000000000) },
        { SG_PUSH_IMM, 1 }, { SG_SLT, 0 }, { SG_RET, 0 }
    };
    CHECK(check_program(signed_fold, 4, 0, 0) == 0);
    return 0;
}

static int test_argument_order(void) {
    const sg_instruction program[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 },
        { SG_SUB, 0 }, { SG_RET, 0 }
    };
    CHECK(check_program(program, 4, 100, 37) == 0);
    CHECK(check_program(program, 4, 37, 100) == 0);
    return 0;
}

static int test_invalid_programs(void) {
    const sg_instruction underflow[] = {
        { SG_ADD, 0 }, { SG_RET, 0 }
    };
    const sg_instruction no_return[] = {
        { SG_PUSH_IMM, 1 }
    };
    const sg_instruction unary_underflow[] = {
        { SG_NEG, 0 }, { SG_RET, 0 }
    };
    const sg_instruction unknown_opcode[] = {
        { 255, 0 }, { SG_RET, 0 }
    };
    const sg_instruction trailing[] = {
        { SG_PUSH_IMM, 1 }, { SG_RET, 0 }, { SG_PUSH_IMM, 2 }
    };
    const sg_program cases[] = {
        { underflow, 2 }, { no_return, 1 }, { trailing, 3 },
        { unary_underflow, 2 }, { unknown_opcode, 2 },
        { NULL, 1 }, { underflow, 0 }
    };

    const sg_program valid = { underflow, 2 };
    CHECK(sg_compile(&valid, NULL, NULL) == SG_INVALID_ARGUMENT);

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        sg_jit *jit = NULL;
        sg_error error;
        CHECK(sg_compile(&cases[i], &jit, &error) != SG_OK);
        CHECK(jit == NULL);
        CHECK(error.message[0] != '\0');
    }
    return 0;
}

static int test_differential_corpus(void) {
    uint64_t seed = UINT64_C(0x9e3779b97f4a7c15);

    for (size_t trial = 0; trial < 10000; ++trial) {
        sg_instruction instructions[160];
        size_t count = 0;
        size_t depth = 0;
        const size_t operations = 12u + (size_t)(random_next(&seed) % 48u);

        instructions[count++] = (sg_instruction){ SG_ARG0, 0 };
        instructions[count++] = (sg_instruction){ SG_ARG1, 0 };
        depth = 2;

        for (size_t i = 0; i < operations; ++i) {
            const uint64_t choice = random_next(&seed);
            if (depth < 2 || (choice & 3u) == 0u) {
                const uint64_t source = random_next(&seed);
                if ((source & 3u) == 0u) {
                    instructions[count++] = (sg_instruction){ SG_ARG0, 0 };
                } else if ((source & 3u) == 1u) {
                    instructions[count++] = (sg_instruction){ SG_ARG1, 0 };
                } else {
                    instructions[count++] = (sg_instruction){
                        SG_PUSH_IMM, random_next(&seed)
                    };
                }
                ++depth;
            } else {
                if (depth >= 1 && (choice & 7u) == 1u) {
                    instructions[count++] = (sg_instruction){
                        (choice & 0x100u) != 0u ? SG_NEG : SG_NOT, 0
                    };
                } else {
                    static const uint8_t binary_ops[] = {
                        SG_ADD, SG_SUB, SG_MUL, SG_XOR, SG_AND,
                        SG_OR, SG_SHL, SG_SHR, SG_EQ, SG_ULT, SG_SLT,
                        SG_ROL, SG_ROR
                    };
                    instructions[count++] = (sg_instruction){
                        binary_ops[(choice >> 8) % 13u], 0
                    };
                    --depth;
                }
            }
        }

        while (depth > 1) {
            instructions[count++] = (sg_instruction){ SG_ADD, 0 };
            --depth;
        }
        instructions[count++] = (sg_instruction){ SG_RET, 0 };

        const uint64_t arg0 = random_next(&seed);
        const uint64_t arg1 = random_next(&seed);
        if (check_program(instructions, count, arg0, arg1) != 0) {
            fprintf(stderr, "differential trial %zu failed\n", trial);
            return 1;
        }
    }

    return 0;
}

static int test_extended_integer_ops(void) {
    const sg_instruction shifts_and_unary[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 67 }, { SG_SHL, 0 },
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 1 }, { SG_SHR, 0 },
        { SG_XOR, 0 }, { SG_NEG, 0 }, { SG_NOT, 0 }, { SG_RET, 0 }
    };
    const sg_instruction equality[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 }, { SG_EQ, 0 }, { SG_RET, 0 }
    };
    const sg_instruction unsigned_less_than[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 }, { SG_ULT, 0 }, { SG_RET, 0 }
    };
    const sg_instruction signed_less_than[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 }, { SG_SLT, 0 }, { SG_RET, 0 }
    };

    CHECK(check_program(shifts_and_unary,
                        sizeof(shifts_and_unary) / sizeof(shifts_and_unary[0]),
                        UINT64_C(0xfedcba9876543210),
                        UINT64_C(0x8000000000000001)) == 0);
    CHECK(check_program(equality, 4, 42, 42) == 0);
    CHECK(check_program(equality, 4, 42, 43) == 0);
    CHECK(check_program(unsigned_less_than, 4, 0, UINT64_MAX) == 0);
    CHECK(check_program(unsigned_less_than, 4, UINT64_MAX, 0) == 0);
    CHECK(check_program(signed_less_than, 4, UINT64_MAX, 0) == 0);
    CHECK(check_program(signed_less_than, 4, 0, UINT64_MAX) == 0);
    CHECK(check_program(signed_less_than, 4,
                        UINT64_C(0x8000000000000000), 1) == 0);
    CHECK(check_program(signed_less_than, 4,
                        UINT64_C(0x7fffffffffffffff),
                        UINT64_C(0x8000000000000000)) == 0);
    const sg_instruction rotate_left[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 }, { SG_ROL, 0 }, { SG_RET, 0 }
    };
    const sg_instruction rotate_right[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 }, { SG_ROR, 0 }, { SG_RET, 0 }
    };
    static const uint64_t rotate_counts[] = { 0, 1, 2, 7, 31, 32, 63, 64, 65, 127 };
    for (size_t i = 0; i < sizeof(rotate_counts) / sizeof(rotate_counts[0]); ++i) {
        const uint64_t value = UINT64_C(0x8123456789abcdef);
        CHECK(check_program(rotate_left, 4, value, rotate_counts[i]) == 0);
        CHECK(check_program(rotate_right, 4, value, rotate_counts[i]) == 0);
    }
    return 0;
}

static int test_optimizer_identities(void) {
    const sg_instruction program[] = {
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, 0 }, { SG_ADD, 0 },
        { SG_PUSH_IMM, 1 }, { SG_MUL, 0 },
        { SG_PUSH_IMM, UINT64_MAX }, { SG_AND, 0 },
        { SG_RET, 0 }
    };
    const sg_program input = { program, 8 };
    sg_jit *jit = NULL;
    sg_error error;
    uint64_t result = 0;

    CHECK(sg_compile(&input, &jit, &error) == SG_OK);
    CHECK(sg_jit_code_size(jit) > 0u);
    CHECK(sg_jit_call(jit, UINT64_C(0x123456789abcdef0), 0, &result) == SG_OK);
    CHECK(result == UINT64_C(0x123456789abcdef0));
    sg_jit_destroy(jit);
    return 0;
}

static int test_optimizer_unary_and_left_identities(void) {
    const sg_instruction unary[] = {
        { SG_PUSH_IMM, UINT64_C(0x123456789abcdef0) },
        { SG_NEG, 0 }, { SG_NOT, 0 }, { SG_RET, 0 }
    };
    const sg_instruction add_left_zero[] = {
        { SG_PUSH_IMM, 0 }, { SG_ARG0, 0 }, { SG_ADD, 0 }, { SG_RET, 0 }
    };
    const sg_instruction multiply_left_one[] = {
        { SG_PUSH_IMM, 1 }, { SG_ARG0, 0 }, { SG_MUL, 0 }, { SG_RET, 0 }
    };
    const sg_instruction multiply_left_zero[] = {
        { SG_PUSH_IMM, 0 }, { SG_ARG0, 0 }, { SG_MUL, 0 }, { SG_RET, 0 }
    };
    const sg_instruction or_left_ones[] = {
        { SG_PUSH_IMM, UINT64_MAX }, { SG_ARG0, 0 },
        { SG_OR, 0 }, { SG_RET, 0 }
    };

    CHECK(check_program(unary, 4, 0, 0) == 0);
    CHECK(check_program(add_left_zero, 4, UINT64_C(0xfedcba9876543210), 0) == 0);
    CHECK(check_program(multiply_left_one, 4, 991, 0) == 0);
    CHECK(check_program(multiply_left_zero, 4, UINT64_MAX, 0) == 0);
    CHECK(check_program(or_left_ones, 4, 0, 0) == 0);

    const sg_program optimized = { add_left_zero, 4 };
    sg_jit *jit = NULL;
    sg_error error;
    CHECK(sg_compile(&optimized, &jit, &error) == SG_OK);
    CHECK(sg_jit_code_size(jit) > 0u);
    CHECK(sg_jit_spill_slots(jit) == 0u);
    sg_jit_destroy(jit);
    return 0;
}

static int test_optimizer_right_annihilators_and_zero_subtract(void) {
    const sg_instruction multiply_right_zero[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 0 }, { SG_MUL, 0 }, { SG_RET, 0 }
    };
    const sg_instruction and_right_zero[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 0 }, { SG_AND, 0 }, { SG_RET, 0 }
    };
    const sg_instruction or_right_ones[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, UINT64_MAX },
        { SG_OR, 0 }, { SG_RET, 0 }
    };
    const sg_instruction zero_minus_arg[] = {
        { SG_PUSH_IMM, 0 }, { SG_ARG0, 0 }, { SG_SUB, 0 }, { SG_RET, 0 }
    };

    CHECK(check_program(multiply_right_zero, 4, UINT64_C(0xdeadbeef), 0) == 0);
    CHECK(check_program(and_right_zero, 4, UINT64_MAX, 0) == 0);
    CHECK(check_program(or_right_ones, 4, 0, 0) == 0);
    CHECK(check_program(zero_minus_arg, 4, UINT64_C(0x123456789abcdef0), 0) == 0);

    const sg_program cases[] = {
        { multiply_right_zero, 4 }, { and_right_zero, 4 },
        { or_right_ones, 4 }, { zero_minus_arg, 4 }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        sg_jit *jit = NULL;
        sg_error error;
        CHECK(sg_compile(&cases[i], &jit, &error) == SG_OK);
        CHECK(sg_jit_code_size(jit) > 0u);
        sg_jit_destroy(jit);
    }
    return 0;
}


static int test_register_allocator_spill_reuse(void) {
    enum { BATCHES = 100, VALUES_PER_BATCH = 16 };
    sg_instruction instructions[1u + BATCHES * 32u + 1u];
    size_t count = 0;
    instructions[count++] = (sg_instruction){ SG_ARG1, 0 };

    for (size_t batch = 0; batch < BATCHES; ++batch) {
        for (size_t value = 0; value < VALUES_PER_BATCH; ++value) {
            instructions[count++] = (sg_instruction){ SG_ARG0, 0 };
        }
        for (size_t value = 1; value < VALUES_PER_BATCH; ++value) {
            instructions[count++] = (sg_instruction){ SG_ADD, 0 };
        }
        instructions[count++] = (sg_instruction){ SG_ADD, 0 };
    }
    instructions[count++] = (sg_instruction){ SG_RET, 0 };

    const sg_program program = { instructions, count };
    sg_jit *jit = NULL;
    sg_error error;
    uint64_t result = 0;
    const uint64_t arg0 = UINT64_C(0x123456789abcdef);
    const uint64_t arg1 = UINT64_C(0xfedcba9876543210);
    const uint64_t expected = arg1 + arg0 * (BATCHES * VALUES_PER_BATCH);

    CHECK(count < SG_MAX_INSTRUCTIONS);
    CHECK(sg_compile(&program, &jit, &error) == SG_OK);
    CHECK(sg_jit_call(jit, arg0, arg1, &result) == SG_OK);
    CHECK(result == expected);
    CHECK(sg_jit_code_size(jit) > 0u);
    CHECK(sg_jit_spill_slots(jit) > 0u);
    sg_jit_destroy(jit);
    return 0;
}

static int test_validation_limits(void) {
    sg_instruction *instructions =
        calloc(SG_MAX_INSTRUCTIONS + 1u, sizeof(*instructions));
    sg_jit *jit = NULL;
    sg_error error;
    CHECK(instructions != NULL);

    for (size_t i = 0; i < SG_MAX_STACK_DEPTH + 1u; ++i) {
        instructions[i] = (sg_instruction){ SG_PUSH_IMM, (uint64_t)i };
    }
    sg_program stack_overflow = {
        instructions, SG_MAX_STACK_DEPTH + 1u
    };
    CHECK(sg_compile(&stack_overflow, &jit, &error) == SG_PROGRAM_TOO_LARGE);
    CHECK(jit == NULL);

    sg_program instruction_overflow = {
        instructions, SG_MAX_INSTRUCTIONS + 1u
    };
    CHECK(sg_compile(&instruction_overflow, &jit, &error) ==
          SG_PROGRAM_TOO_LARGE);
    CHECK(jit == NULL);
    free(instructions);
    return 0;
}

typedef struct thread_context {
    const sg_jit *jit;
    uint64_t base;
    int failed;
} thread_context;

static void *concurrent_worker(void *opaque) {
    thread_context *context = opaque;

    for (uint64_t i = 0; i < 20000; ++i) {
        const uint64_t left = context->base + i;
        const uint64_t right = i * 17u;
        uint64_t result = 0;
        if (sg_jit_call(context->jit, left, right, &result) != SG_OK ||
            result != left + right) {
            context->failed = 1;
            break;
        }
    }
    return NULL;
}

static int test_concurrent_execution(void) {
    const sg_instruction instructions[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 }, { SG_ADD, 0 }, { SG_RET, 0 }
    };
    const sg_program program = { instructions, 4 };
    pthread_t threads[4];
    thread_context contexts[4];
    sg_jit *jit = NULL;
    sg_error error;

    CHECK(sg_compile(&program, &jit, &error) == SG_OK);
    size_t created = 0;
    int failed = 0;

    for (size_t i = 0; i < 4; ++i) {
        contexts[i] = (thread_context){ jit, (uint64_t)i << 32, 0 };
        if (pthread_create(&threads[i], NULL, concurrent_worker,
                           &contexts[i]) != 0) {
            failed = 1;
            break;
        }
        ++created;
    }
    for (size_t i = 0; i < created; ++i) {
        if (pthread_join(threads[i], NULL) != 0 || contexts[i].failed != 0) {
            failed = 1;
        }
    }
    sg_jit_destroy(jit);
    CHECK(failed == 0);
    return 0;
}

static int compiled_code_size(const sg_instruction *instructions,
                             size_t count, size_t *size_out) {
    const sg_program program = { instructions, count };
    sg_jit *jit = NULL;
    sg_error error;

    if (size_out == NULL || sg_compile(&program, &jit, &error) != SG_OK) {
        return 1;
    }
    *size_out = sg_jit_code_size(jit);
    sg_jit_destroy(jit);
    return 0;
}

static int test_optimizer_identical_subexpressions(void) {
    const sg_instruction xor_same[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 }, { SG_ADD, 0 },
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 }, { SG_ADD, 0 },
        { SG_XOR, 0 }, { SG_RET, 0 }
    };
    const sg_instruction sub_same[] = {
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 11 }, { SG_MUL, 0 },
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 11 }, { SG_MUL, 0 },
        { SG_SUB, 0 }, { SG_RET, 0 }
    };
    const sg_instruction eq_same[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 3 }, { SG_XOR, 0 },
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 3 }, { SG_XOR, 0 },
        { SG_EQ, 0 }, { SG_RET, 0 }
    };
    const sg_instruction ult_same[] = {
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 5 }, { SG_OR, 0 },
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 5 }, { SG_OR, 0 },
        { SG_ULT, 0 }, { SG_RET, 0 }
    };
    const sg_instruction slt_same[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 5 }, { SG_OR, 0 },
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 5 }, { SG_OR, 0 },
        { SG_SLT, 0 }, { SG_RET, 0 }
    };
    const sg_instruction and_same[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 9 }, { SG_ADD, 0 },
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 9 }, { SG_ADD, 0 },
        { SG_AND, 0 }, { SG_RET, 0 }
    };
    const sg_instruction or_same[] = {
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 13 }, { SG_XOR, 0 },
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 13 }, { SG_XOR, 0 },
        { SG_OR, 0 }, { SG_RET, 0 }
    };
    const sg_instruction and_once[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 9 }, { SG_ADD, 0 }, { SG_RET, 0 }
    };
    const sg_instruction or_once[] = {
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 13 }, { SG_XOR, 0 }, { SG_RET, 0 }
    };
    size_t xor_size = 0;
    size_t sub_size = 0;
    size_t eq_size = 0;
    size_t ult_size = 0;
    size_t slt_size = 0;
    size_t and_duplicate_size = 0;
    size_t and_single_size = 0;
    size_t or_duplicate_size = 0;
    size_t or_single_size = 0;

    CHECK(check_program(xor_same, 8, UINT64_C(0x12345678), 19) == 0);
    CHECK(check_program(sub_same, 8, 7, UINT64_C(0xfedcba9876543210)) == 0);
    CHECK(check_program(eq_same, 8, UINT64_MAX, 0) == 0);
    CHECK(check_program(ult_same, 8, 0, UINT64_MAX) == 0);
    CHECK(check_program(slt_same, 8, UINT64_MAX, 0) == 0);
    CHECK(check_program(and_same, 8, UINT64_C(0xabcdef), 0) == 0);
    CHECK(check_program(or_same, 8, 0, UINT64_C(0xdeadbeef)) == 0);

    CHECK(compiled_code_size(xor_same, 8, &xor_size) == 0);
    CHECK(compiled_code_size(sub_same, 8, &sub_size) == 0);
    CHECK(compiled_code_size(eq_same, 8, &eq_size) == 0);
    CHECK(compiled_code_size(ult_same, 8, &ult_size) == 0);
    CHECK(compiled_code_size(slt_same, 8, &slt_size) == 0);
    CHECK(xor_size > 0u && xor_size == sub_size &&
          xor_size == eq_size && xor_size == ult_size && xor_size == slt_size);
    CHECK(compiled_code_size(and_same, 8, &and_duplicate_size) == 0);
    CHECK(compiled_code_size(and_once, 4, &and_single_size) == 0);
    CHECK(compiled_code_size(or_same, 8, &or_duplicate_size) == 0);
    CHECK(compiled_code_size(or_once, 4, &or_single_size) == 0);
    CHECK(and_duplicate_size == and_single_size);
    CHECK(or_duplicate_size == or_single_size);

    /*
     * Structural equality must distinguish both input operands and immediates.
     * These pairs look similar but are not equivalent expressions.
     */
    const sg_instruction different_arguments[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 }, { SG_ADD, 0 },
        { SG_ARG1, 0 }, { SG_PUSH_IMM, 7 }, { SG_ADD, 0 },
        { SG_XOR, 0 }, { SG_RET, 0 }
    };
    const sg_instruction different_immediates[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 }, { SG_ADD, 0 },
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 8 }, { SG_ADD, 0 },
        { SG_XOR, 0 }, { SG_RET, 0 }
    };
    size_t different_arguments_size = 0;
    size_t different_immediates_size = 0;

    CHECK(check_program(different_arguments, 8, 19, 41) == 0);
    CHECK(check_program(different_immediates, 8, UINT64_MAX, 0) == 0);
    CHECK(compiled_code_size(different_arguments, 8,
                             &different_arguments_size) == 0);
    CHECK(compiled_code_size(different_immediates, 8,
                             &different_immediates_size) == 0);
    CHECK(different_arguments_size > xor_size);
    CHECK(different_immediates_size > xor_size);
    return 0;
}

static int test_optimizer_nested_expression_rewrites(void) {
    const sg_instruction right_annihilator[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 }, { SG_ADD, 0 },
        { SG_PUSH_IMM, 0 }, { SG_MUL, 0 }, { SG_RET, 0 }
    };
    const sg_instruction left_identity[] = {
        { SG_PUSH_IMM, 0 }, { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 },
        { SG_ADD, 0 }, { SG_ADD, 0 }, { SG_RET, 0 }
    };
    const sg_instruction left_annihilator[] = {
        { SG_PUSH_IMM, 0 }, { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 },
        { SG_ADD, 0 }, { SG_MUL, 0 }, { SG_RET, 0 }
    };
    const sg_instruction zero_minus_expression[] = {
        { SG_PUSH_IMM, 0 }, { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 },
        { SG_ADD, 0 }, { SG_SUB, 0 }, { SG_RET, 0 }
    };
    const sg_instruction right_identity[] = {
        { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 }, { SG_ADD, 0 },
        { SG_PUSH_IMM, 0 }, { SG_ADD, 0 }, { SG_RET, 0 }
    };
    const sg_instruction rotate_left_zero[] = {
        { SG_PUSH_IMM, 0 }, { SG_ARG0, 0 }, { SG_PUSH_IMM, 7 },
        { SG_ADD, 0 }, { SG_ROL, 0 }, { SG_RET, 0 }
    };
    const sg_instruction rotate_right_zero[] = {
        { SG_PUSH_IMM, 0 }, { SG_ARG1, 0 }, { SG_PUSH_IMM, 63 },
        { SG_XOR, 0 }, { SG_ROR, 0 }, { SG_RET, 0 }
    };
    const sg_instruction constant_zero[] = {
        { SG_PUSH_IMM, 0 }, { SG_RET, 0 }
    };
    size_t rotate_left_size = 0;
    size_t rotate_right_size = 0;
    size_t constant_zero_size = 0;

    CHECK(check_program(right_annihilator, 6, 91, 0) == 0);
    CHECK(check_program(left_identity, 6, 91, 0) == 0);
    CHECK(check_program(left_annihilator, 6, 91, 0) == 0);
    CHECK(check_program(zero_minus_expression, 6, 91, 0) == 0);
    CHECK(check_program(right_identity, 6, 91, 0) == 0);
    CHECK(check_program(rotate_left_zero, 6, UINT64_MAX, 0) == 0);
    CHECK(check_program(rotate_right_zero, 6, 0, UINT64_MAX) == 0);
    CHECK(compiled_code_size(rotate_left_zero, 6, &rotate_left_size) == 0);
    CHECK(compiled_code_size(rotate_right_zero, 6, &rotate_right_size) == 0);
    CHECK(compiled_code_size(constant_zero, 2, &constant_zero_size) == 0);
    CHECK(rotate_left_size == constant_zero_size);
    CHECK(rotate_right_size == constant_zero_size);
    return 0;
}

extern uint64_t sg_test_call_preserving_callee_saved(
    const sg_jit *jit, uint64_t arg0, uint64_t arg1, uint64_t *result);

static int test_system_v_callee_saved_registers(void) {
    const sg_instruction instructions[] = {
        { SG_ARG0, 0 }, { SG_ARG1, 0 }, { SG_ADD, 0 }, { SG_RET, 0 }
    };
    const sg_program program = { instructions, 4 };
    sg_jit *jit = NULL;
    sg_error error;
    uint64_t result = 0;

    CHECK(sg_compile(&program, &jit, &error) == SG_OK);
    CHECK(sg_test_call_preserving_callee_saved(jit, 19, 23, &result) == 0);
    CHECK(result == 42);
    sg_jit_destroy(jit);
    return 0;
}

static int test_machine_code_export(void) {
    const sg_instruction instructions[] = {
        { SG_ARG0, 0 }, { SG_RET, 0 }
    };
    const sg_program program = { instructions, 2 };
    sg_jit *jit = NULL;
    sg_error error;
    uint8_t bytes[64];
    uint8_t exact[64];
    size_t required = 0;
    uint64_t result = 0;

    CHECK(sg_jit_code_size(NULL) == 0u);
    CHECK(sg_jit_call(NULL, 1, 2, &result) == SG_INVALID_ARGUMENT);
    CHECK(sg_compile(&program, &jit, &error) == SG_OK);
    CHECK(sg_jit_call(jit, 1, 2, NULL) == SG_INVALID_ARGUMENT);
    CHECK(sg_jit_copy_code(NULL, bytes, sizeof(bytes), &required) ==
          SG_INVALID_ARGUMENT);
    CHECK(sg_jit_copy_code(jit, NULL, 0, &required) == SG_OK);
    CHECK(required == sg_jit_code_size(jit));
    CHECK(required >= 5u && required < sizeof(exact));
    CHECK(sg_jit_copy_code(jit, bytes, required - 1u, &required) ==
          SG_BUFFER_TOO_SMALL);
    CHECK(required == sg_jit_code_size(jit));
    memset(exact, 0xa5, sizeof(exact));
    CHECK(sg_jit_copy_code(jit, exact, required, &required) == SG_OK);
    CHECK(exact[required] == 0xa5);
    CHECK(sg_jit_copy_code(jit, bytes, sizeof(bytes), &required) == SG_OK);
    CHECK(memcmp(bytes, exact, required) == 0);
    CHECK(bytes[0] == 0xf3 && bytes[1] == 0x0f &&
          bytes[2] == 0x1e && bytes[3] == 0xfa);
    CHECK(bytes[required - 1u] == 0xc3);
    CHECK(sg_jit_copy_code(jit, NULL, 1u, &required) == SG_INVALID_ARGUMENT);
    CHECK(sg_jit_copy_code(jit, bytes, sizeof(bytes), NULL) ==
          SG_INVALID_ARGUMENT);
    CHECK(strcmp(sg_status_name(SG_BUFFER_TOO_SMALL), "buffer too small") == 0);
    CHECK(sg_jit_call(jit, UINT64_C(0x123456789abcdef0), 0, &result) == SG_OK);
    CHECK(result == UINT64_C(0x123456789abcdef0));
    sg_jit_destroy(jit);
    sg_jit_destroy(NULL);
    return 0;
}


static int test_differential_boundary_matrix(void) {
    static const uint64_t boundaries[] = {
        0, 1, 2, 3, 7, 31, 32, 63, 64, 65,
        UINT64_C(0x7fffffffffffffff), UINT64_MAX,
        UINT64_C(0x8000000000000000),
        UINT64_C(0xaaaaaaaaaaaaaaaa),
        UINT64_C(0x5555555555555555)
    };
    static const uint8_t binary_ops[] = {
        SG_ADD, SG_SUB, SG_MUL, SG_XOR, SG_AND,
        SG_OR, SG_SHL, SG_SHR, SG_EQ, SG_ULT, SG_SLT,
        SG_ROL, SG_ROR
    };
    uint64_t seed = UINT64_C(0xd1b54a32d192ed03);

    for (size_t trial = 0; trial < 1024; ++trial) {
        sg_instruction instructions[128];
        size_t count = 0;
        size_t depth = 0;
        const size_t operations = 8u + (size_t)(random_next(&seed) % 32u);

        instructions[count++] = (sg_instruction){ SG_ARG0, 0 };
        instructions[count++] = (sg_instruction){ SG_ARG1, 0 };
        depth = 2;
        for (size_t i = 0; i < operations; ++i) {
            const uint64_t choice = random_next(&seed);
            if (depth < 2u || (choice & 3u) == 0u) {
                const uint64_t source = random_next(&seed);
                if ((source & 3u) == 0u) {
                    instructions[count++] = (sg_instruction){ SG_ARG0, 0 };
                } else if ((source & 3u) == 1u) {
                    instructions[count++] = (sg_instruction){ SG_ARG1, 0 };
                } else {
                    instructions[count++] = (sg_instruction){
                        SG_PUSH_IMM, random_next(&seed)
                    };
                }
                ++depth;
            } else if ((choice & 7u) == 1u) {
                instructions[count++] = (sg_instruction){
                    (choice & 0x100u) != 0u ? SG_NEG : SG_NOT, 0
                };
            } else {
                instructions[count++] = (sg_instruction){
                    binary_ops[(choice >> 8) % 13u], 0
                };
                --depth;
            }
        }
        while (depth > 1u) {
            instructions[count++] = (sg_instruction){ SG_ADD, 0 };
            --depth;
        }
        instructions[count++] = (sg_instruction){ SG_RET, 0 };

        const sg_program program = { instructions, count };
        sg_jit *jit = NULL;
        sg_error error;
        CHECK(sg_compile(&program, &jit, &error) == SG_OK);

        for (size_t i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); ++i) {
            const uint64_t a = boundaries[i];
            const uint64_t b = boundaries[
                (i * 7u + trial) %
                (sizeof(boundaries) / sizeof(boundaries[0]))];
            uint64_t actual = 0;
            const uint64_t expected = reference(&program, a, b);
            CHECK(sg_jit_call(jit, a, b, &actual) == SG_OK);
            if (actual != expected) {
                fprintf(stderr,
                        "boundary differential mismatch: program=%zu input=%zu "
                        "got=%016" PRIx64 " expected=%016" PRIx64 "\n",
                        trial, i, actual, expected);
                sg_jit_destroy(jit);
                return 1;
            }
        }
        sg_jit_destroy(jit);
    }
    return 0;
}

static int test_binary_constant_boundary_matrix(void) {
    static const uint64_t constants[] = {
        0, 1, 2, 3, 63, 64, 65,
        UINT64_C(0x7fffffffffffffff),
        UINT64_C(0x8000000000000000),
        UINT64_MAX,
        UINT64_C(0xaaaaaaaaaaaaaaaa),
        UINT64_C(0x5555555555555555)
    };
    static const uint64_t inputs[] = {
        0, 1, 2, 31, 63, 64, 65,
        UINT64_C(0x7fffffffffffffff),
        UINT64_C(0x8000000000000000),
        UINT64_MAX,
        UINT64_C(0xaaaaaaaaaaaaaaaa),
        UINT64_C(0x5555555555555555)
    };
    static const uint8_t operations[] = {
        SG_ADD, SG_SUB, SG_MUL, SG_XOR, SG_AND, SG_OR,
        SG_SHL, SG_SHR, SG_EQ, SG_ULT, SG_SLT, SG_ROL, SG_ROR
    };

    for (size_t op = 0; op < sizeof(operations) / sizeof(operations[0]); ++op) {
        for (size_t constant = 0;
             constant < sizeof(constants) / sizeof(constants[0]); ++constant) {
            for (size_t constant_on_left = 0; constant_on_left < 2;
                 ++constant_on_left) {
                sg_instruction instructions[4];
                instructions[0] = constant_on_left
                    ? (sg_instruction){ SG_PUSH_IMM, constants[constant] }
                    : (sg_instruction){ SG_ARG0, 0 };
                instructions[1] = constant_on_left
                    ? (sg_instruction){ SG_ARG0, 0 }
                    : (sg_instruction){ SG_PUSH_IMM, constants[constant] };
                instructions[2] = (sg_instruction){ operations[op], 0 };
                instructions[3] = (sg_instruction){ SG_RET, 0 };

                const sg_program program = { instructions, 4 };
                sg_jit *jit = NULL;
                sg_error error;
                CHECK(sg_compile(&program, &jit, &error) == SG_OK);
                CHECK(jit != NULL && sg_jit_code_size(jit) != 0u);

                for (size_t input = 0;
                     input < sizeof(inputs) / sizeof(inputs[0]); ++input) {
                    const uint64_t arg0 = inputs[input];
                    const uint64_t arg1 = inputs[
                        (input * 5u + constant) %
                        (sizeof(inputs) / sizeof(inputs[0]))];
                    const uint64_t expected = reference(&program, arg0, arg1);
                    uint64_t actual = 0;
                    if (sg_jit_call(jit, arg0, arg1, &actual) != SG_OK ||
                        actual != expected) {
                        fprintf(stderr,
                            "constant-boundary mismatch: opcode=%u constant=%zu "
                            "side=%zu input=%zu got=%016" PRIx64
                            " expected=%016" PRIx64 "\n",
                            (unsigned)operations[op], constant,
                            constant_on_left, input, actual, expected);
                        sg_jit_destroy(jit);
                        return 1;
                    }
                }
                sg_jit_destroy(jit);
            }
        }
    }
    return 0;
}

static int test_register_allocator_spill_shift_interactions(void) {
    const sg_instruction instructions[] = {
        { SG_PUSH_IMM, UINT64_C(0x123456789abcdef0) },
        { SG_PUSH_IMM, UINT64_C(0xfedcba9876543210) },
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, UINT64_C(0xaaaaaaaaaaaaaaaa) },
        { SG_PUSH_IMM, UINT64_C(0x5555555555555555) },
        { SG_PUSH_IMM, 11 },
        { SG_ARG1, 0 },
        { SG_SHL, 0 },
        { SG_XOR, 0 },
        { SG_MUL, 0 },
        { SG_ADD, 0 },
        { SG_XOR, 0 },
        { SG_ADD, 0 },
        { SG_RET, 0 }
    };
    const sg_program program = { instructions,
        sizeof(instructions) / sizeof(instructions[0]) };
    sg_jit *jit = NULL;
    sg_error error;

    CHECK(check_program(instructions, program.count,
                        UINT64_C(0x8123456789abcdef), 67) == 0);
    CHECK(sg_compile(&program, &jit, &error) == SG_OK);
    CHECK(sg_jit_spill_slots(jit) > 0u);
    sg_jit_destroy(jit);
    return 0;
}

int main(void) {
    CHECK(test_basic_arithmetic() == 0);
    CHECK(test_unsigned_wraparound() == 0);
    CHECK(test_constant_folding() == 0);
    CHECK(test_optimizer_identities() == 0);
    CHECK(test_optimizer_unary_and_left_identities() == 0);
    CHECK(test_optimizer_right_annihilators_and_zero_subtract() == 0);
    CHECK(test_optimizer_identical_subexpressions() == 0);
    CHECK(test_optimizer_nested_expression_rewrites() == 0);
    CHECK(test_register_allocator_spill_reuse() == 0);
    CHECK(test_register_allocator_spill_shift_interactions() == 0);
    CHECK(test_argument_order() == 0);
    CHECK(test_extended_integer_ops() == 0);
    CHECK(test_invalid_programs() == 0);
    CHECK(test_validation_limits() == 0);
    CHECK(test_concurrent_execution() == 0);
    CHECK(test_system_v_callee_saved_registers() == 0);
    CHECK(test_machine_code_export() == 0);
    CHECK(test_differential_corpus() == 0);
    CHECK(test_differential_boundary_matrix() == 0);
    CHECK(test_binary_constant_boundary_matrix() == 0);
    puts("SINGULARITY: all JIT tests passed (10,000 random programs, 15,360 boundary executions, 3,744 constant-boundary executions, concurrent execution)");
    return 0;
}
