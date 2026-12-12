#define _POSIX_C_SOURCE 200809L

#include "singularity.h"

#include <inttypes.h>
#include <stdio.h>
#include <time.h>

#define ITERATIONS UINT64_C(2000000)

static uint64_t interpret(const sg_program *program, uint64_t arg0,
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
            case SG_NEG:
                stack[depth - 1u] = 0u - stack[depth - 1u]; break;
            case SG_NOT:
                stack[depth - 1u] = ~stack[depth - 1u]; break;
            case SG_RET: return stack[0];
            default: return 0;
        }
    }
    return 0;
}

static double elapsed_seconds(struct timespec start, struct timespec end) {
    return (double)(end.tv_sec - start.tv_sec) +
           (double)(end.tv_nsec - start.tv_nsec) / 1e9;
}

int main(void) {
    const sg_instruction instructions[] = {
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, UINT64_C(0x9e3779b97f4a7c15) },
        { SG_MUL, 0 },
        { SG_ARG1, 0 },
        { SG_ADD, 0 },
        { SG_PUSH_IMM, 13 },
        { SG_SHL, 0 },
        { SG_PUSH_IMM, UINT64_C(0xa5a5a5a5a5a5a5a5) },
        { SG_XOR, 0 },
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, 7 },
        { SG_SHR, 0 },
        { SG_ADD, 0 },
        { SG_RET, 0 }
    };
    const sg_program program = {
        instructions, sizeof(instructions) / sizeof(instructions[0])
    };
    sg_jit *jit = NULL;
    sg_error error;
    struct timespec start;
    struct timespec end;
    volatile uint64_t jit_checksum = 0;
    volatile uint64_t interpreter_checksum = 0;

    if (sg_compile(&program, &jit, &error) != SG_OK) {
        fprintf(stderr, "JIT compile failed: %s\n", error.message);
        return 1;
    }

    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) {
        sg_jit_destroy(jit);
        return 1;
    }
    for (uint64_t i = 0; i < ITERATIONS; ++i) {
        uint64_t result = 0;
        if (sg_jit_call(jit, i * UINT64_C(0x123456789),
                        i ^ UINT64_C(0xfedcba987), &result) != SG_OK) {
            sg_jit_destroy(jit);
            return 1;
        }
        jit_checksum += result;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &end) != 0) {
        sg_jit_destroy(jit);
        return 1;
    }
    const double jit_seconds = elapsed_seconds(start, end);

    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) {
        sg_jit_destroy(jit);
        return 1;
    }
    for (uint64_t i = 0; i < ITERATIONS; ++i) {
        interpreter_checksum += interpret(
            &program, i * UINT64_C(0x123456789),
            i ^ UINT64_C(0xfedcba987));
    }
    if (clock_gettime(CLOCK_MONOTONIC, &end) != 0) {
        sg_jit_destroy(jit);
        return 1;
    }
    const double interpreter_seconds = elapsed_seconds(start, end);

    if (jit_checksum != interpreter_checksum) {
        fprintf(stderr, "checksum mismatch: JIT=%" PRIu64
                        " interpreter=%" PRIu64 "\n",
                jit_checksum, interpreter_checksum);
        sg_jit_destroy(jit);
        return 1;
    }

    printf("iterations: %" PRIu64 "\n", ITERATIONS);
    printf("generated code: %zu bytes\n", sg_jit_code_size(jit));
    printf("JIT:         %.2f ns/call\n",
           jit_seconds * 1e9 / (double)ITERATIONS);
    printf("interpreter: %.2f ns/call\n",
           interpreter_seconds * 1e9 / (double)ITERATIONS);
    printf("checksum:    %" PRIu64 "\n", (uint64_t)jit_checksum);
    sg_jit_destroy(jit);
    return 0;
}
