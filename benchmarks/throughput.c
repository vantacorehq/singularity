#define _POSIX_C_SOURCE 200809L

#include "singularity.h"

#include <inttypes.h>
#include <stdio.h>
#include <time.h>

#define ITERATIONS UINT64_C(2000000)
#define WARMUP_ITERATIONS UINT64_C(100000)
#define SAMPLE_COUNT 21u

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
            case SG_SLT:
                right = stack[--depth]; left = stack[--depth];
                stack[depth++] = (int64_t)left < (int64_t)right ? 1u : 0u; break;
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

static int measure_jit(const sg_jit *jit, uint64_t iterations,
                       double *seconds, uint64_t *checksum) {
    struct timespec start;
    struct timespec end;
    volatile uint64_t sum = 0;

    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) return 1;
    for (uint64_t i = 0; i < iterations; ++i) {
        uint64_t result = 0;
        if (sg_jit_call(jit, i * UINT64_C(0x123456789),
                        i ^ UINT64_C(0xfedcba987), &result) != SG_OK) {
            return 1;
        }
        sum += result;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &end) != 0) return 1;

    *seconds = elapsed_seconds(start, end);
    *checksum = (uint64_t)sum;
    return 0;
}

static int measure_interpreter(const sg_program *program, uint64_t iterations,
                               double *seconds, uint64_t *checksum) {
    struct timespec start;
    struct timespec end;
    volatile uint64_t sum = 0;

    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) return 1;
    for (uint64_t i = 0; i < iterations; ++i) {
        sum += interpret(program, i * UINT64_C(0x123456789),
                         i ^ UINT64_C(0xfedcba987));
    }
    if (clock_gettime(CLOCK_MONOTONIC, &end) != 0) return 1;

    *seconds = elapsed_seconds(start, end);
    *checksum = (uint64_t)sum;
    return 0;
}

static void sort_samples(double *samples, size_t count) {
    for (size_t i = 1; i < count; ++i) {
        const double value = samples[i];
        size_t position = i;
        while (position > 0 && samples[position - 1u] > value) {
            samples[position] = samples[position - 1u];
            --position;
        }
        samples[position] = value;
    }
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
    double jit_samples[SAMPLE_COUNT];
    double interpreter_samples[SAMPLE_COUNT];
    uint64_t jit_checksum = 0;
    uint64_t interpreter_checksum = 0;

    if (sg_compile(&program, &jit, &error) != SG_OK) {
        fprintf(stderr, "JIT compile failed: %s\n", error.message);
        return 1;
    }

    /* Warm both paths before collecting timed samples. */
    double ignored_seconds;
    if (measure_jit(jit, WARMUP_ITERATIONS, &ignored_seconds, &jit_checksum) != 0 ||
        measure_interpreter(&program, WARMUP_ITERATIONS, &ignored_seconds,
                            &interpreter_checksum) != 0 ||
        jit_checksum != interpreter_checksum) {
        fprintf(stderr, "warm-up failed or produced different checksums\n");
        sg_jit_destroy(jit);
        return 1;
    }

    for (size_t sample = 0; sample < SAMPLE_COUNT; ++sample) {
        if ((sample & 1u) == 0) {
            if (measure_jit(jit, ITERATIONS, &jit_samples[sample],
                            &jit_checksum) != 0 ||
                measure_interpreter(&program, ITERATIONS,
                                    &interpreter_samples[sample],
                                    &interpreter_checksum) != 0) {
                sg_jit_destroy(jit);
                return 1;
            }
        } else {
            if (measure_interpreter(&program, ITERATIONS,
                                    &interpreter_samples[sample],
                                    &interpreter_checksum) != 0 ||
                measure_jit(jit, ITERATIONS, &jit_samples[sample],
                            &jit_checksum) != 0) {
                sg_jit_destroy(jit);
                return 1;
            }
        }

        if (jit_checksum != interpreter_checksum) {
            fprintf(stderr, "checksum mismatch in sample %zu: JIT=%" PRIu64
                            " interpreter=%" PRIu64 "\n",
                    sample, jit_checksum, interpreter_checksum);
            sg_jit_destroy(jit);
            return 1;
        }
    }

    sort_samples(jit_samples, SAMPLE_COUNT);
    sort_samples(interpreter_samples, SAMPLE_COUNT);

    printf("iterations per sample: %" PRIu64 "\n", ITERATIONS);
    printf("samples: %u (warm-up: %" PRIu64 " iterations)\n",
           SAMPLE_COUNT, WARMUP_ITERATIONS);
    printf("generated code: %zu bytes\n", sg_jit_code_size(jit));
    printf("JIT latency:         p50=%.2f ns/call p99=%.2f ns/call\n",
           jit_samples[SAMPLE_COUNT / 2u] * 1e9 / (double)ITERATIONS,
           jit_samples[SAMPLE_COUNT - 1u] * 1e9 / (double)ITERATIONS);
    printf("JIT throughput:      p50=%.0f calls/s at_p99_latency=%.0f calls/s\n",
           (double)ITERATIONS / jit_samples[SAMPLE_COUNT / 2u],
           (double)ITERATIONS / jit_samples[SAMPLE_COUNT - 1u]);
    printf("interpreter latency: p50=%.2f ns/call p99=%.2f ns/call\n",
           interpreter_samples[SAMPLE_COUNT / 2u] * 1e9 / (double)ITERATIONS,
           interpreter_samples[SAMPLE_COUNT - 1u] * 1e9 / (double)ITERATIONS);
    printf("interpreter throughput: p50=%.0f calls/s at_p99_latency=%.0f calls/s\n",
           (double)ITERATIONS / interpreter_samples[SAMPLE_COUNT / 2u],
           (double)ITERATIONS / interpreter_samples[SAMPLE_COUNT - 1u]);
    printf("median speedup:     %.2fx\n",
           interpreter_samples[SAMPLE_COUNT / 2u] /
           jit_samples[SAMPLE_COUNT / 2u]);
    printf("verified checksum:  %" PRIu64 "\n", jit_checksum);
    sg_jit_destroy(jit);
    return 0;
}
