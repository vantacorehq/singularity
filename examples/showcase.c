#define _POSIX_C_SOURCE 200809L
#include "singularity.h"
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define VECTORS 4096u

typedef struct {
    const char *name;
    const char *description;
    const sg_instruction *code;
    size_t count;
} kernel;

static uint64_t reference(const sg_program *p, uint64_t a, uint64_t b) {
    uint64_t s[SG_MAX_STACK_DEPTH];
    size_t n = 0;
    for (size_t i = 0; i < p->count; ++i) {
        const sg_instruction *x = &p->instructions[i];
        uint64_t l, r;
        switch (x->opcode) {
        case SG_PUSH_IMM: s[n++] = x->immediate; break;
        case SG_ARG0: s[n++] = a; break;
        case SG_ARG1: s[n++] = b; break;
        case SG_ADD: r=s[--n]; l=s[--n]; s[n++]=l+r; break;
        case SG_SUB: r=s[--n]; l=s[--n]; s[n++]=l-r; break;
        case SG_MUL: r=s[--n]; l=s[--n]; s[n++]=l*r; break;
        case SG_XOR: r=s[--n]; l=s[--n]; s[n++]=l^r; break;
        case SG_AND: r=s[--n]; l=s[--n]; s[n++]=l&r; break;
        case SG_OR:  r=s[--n]; l=s[--n]; s[n++]=l|r; break;
        case SG_SHL: r=s[--n]; l=s[--n]; s[n++]=l<<(r&63u); break;
        case SG_SHR: r=s[--n]; l=s[--n]; s[n++]=l>>(r&63u); break;
        case SG_EQ:  r=s[--n]; l=s[--n]; s[n++]=(l==r); break;
        case SG_ULT: r=s[--n]; l=s[--n]; s[n++]=(l<r); break;
        case SG_SLT: r=s[--n]; l=s[--n]; s[n++]=((l ^ UINT64_C(0x8000000000000000)) < (r ^ UINT64_C(0x8000000000000000))); break;
        case SG_NEG: s[n-1u]=0u-s[n-1u]; break;
        case SG_NOT: s[n-1u]=~s[n-1u]; break;
        case SG_RET: return s[0];
        default: abort();
        }
    }
    abort();
}

static uint64_t random_next(uint64_t *x) {
    uint64_t z = (*x += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

static int run(const kernel *k, size_t index, size_t kernel_count, uint64_t *total) {
    const sg_program p = { k->code, k->count };
    sg_jit *jit = NULL;
    sg_error error;
    sg_status status = sg_compile(&p, &jit, &error);
    if (status != SG_OK) {
        fprintf(stderr, "compile failed: %s (%s), IR[%zu]\n",
                error.message, sg_status_name(status), error.instruction_index);
        return 1;
    }

    printf("\n[%zu/%zu] %s\n  %s\n", index + 1u, kernel_count, k->name, k->description);
    printf("  IR: %zu instructions | native code: %zu bytes\n",
           k->count, sg_jit_code_size(jit));

    size_t bytes_count = 0;
    if (sg_jit_copy_code(jit, NULL, 0, &bytes_count) != SG_OK || bytes_count == 0) {
        sg_jit_destroy(jit);
        return 1;
    }
    uint8_t *bytes = malloc(bytes_count);
    if (bytes == NULL ||
        sg_jit_copy_code(jit, bytes, bytes_count, &bytes_count) != SG_OK) {
        free(bytes);
        sg_jit_destroy(jit);
        return 1;
    }
    printf("  x86-64: ");
    for (size_t i = 0; i < bytes_count; ++i)
        printf("%02x%s", bytes[i], i + 1u == bytes_count ? "\n" : " ");
    free(bytes);

    uint64_t state = UINT64_C(0x6a09e667f3bcc909) ^ (uint64_t)index;
    uint64_t checksum = 0;
    for (size_t i = 0; i < VECTORS; ++i) {
        uint64_t a = random_next(&state), b = random_next(&state), actual = 0;
        uint64_t expected = reference(&p, a, b);
        if (sg_jit_call(jit, a, b, &actual) != SG_OK || actual != expected) {
            fprintf(stderr, "differential mismatch at vector %zu\n", i);
            sg_jit_destroy(jit);
            return 1;
        }
        checksum += actual;
    }
    printf("  differential: %u/%u vectors verified\n", VECTORS, VECTORS);

    for (size_t i = 0; i < 3; ++i) {
        uint64_t a = UINT64_C(0x1020304050607080) + i * 97u;
        uint64_t b = UINT64_C(0xfedcba9876543210) - i * 31u;
        uint64_t result = 0;
        if (sg_jit_call(jit, a, b, &result) != SG_OK) {
            sg_jit_destroy(jit);
            return 1;
        }
        printf("  run[%zu] (%016" PRIx64 ", %016" PRIx64 ") -> %016" PRIx64 "\n",
               i, a, b, result);
    }
    printf("  checksum: %016" PRIx64 "\n", checksum);
    *total ^= checksum + ((uint64_t)index << 56);
    sg_jit_destroy(jit);
    return 0;
}

int main(void) {
    static const sg_instruction multiply_accumulate[] = {
        {SG_ARG0,0}, {SG_PUSH_IMM,UINT64_C(0x9e3779b97f4a7c15)},
        {SG_MUL,0}, {SG_ARG1,0}, {SG_ADD,0}, {SG_RET,0}
    };
    static const sg_instruction bit_mix[] = {
        {SG_ARG0,0}, {SG_ARG1,0}, {SG_XOR,0}, {SG_PUSH_IMM,17},
        {SG_SHL,0}, {SG_ARG0,0}, {SG_PUSH_IMM,11}, {SG_SHR,0},
        {SG_XOR,0}, {SG_RET,0}
    };
    static const sg_instruction predicate[] = {
        {SG_ARG0,0}, {SG_ARG1,0}, {SG_ULT,0},
        {SG_ARG0,0}, {SG_ARG1,0}, {SG_EQ,0}, {SG_ADD,0}, {SG_RET,0}
    };
    static const sg_instruction signed_predicate[] = {
        {SG_ARG0,0}, {SG_ARG1,0}, {SG_SLT,0}, {SG_RET,0}
    };
    const kernel kernels[] = {
        {"multiply-accumulate", "64-bit modular multiplication and accumulation.",
         multiply_accumulate, sizeof(multiply_accumulate)/sizeof(*multiply_accumulate)},
        {"bit-mix", "Variable shifts, XOR and addition in native code.",
         bit_mix, sizeof(bit_mix)/sizeof(*bit_mix)},
        {"unsigned-predicate", "Unsigned comparison and equality via CPU flags.",
         predicate, sizeof(predicate)/sizeof(*predicate)},
        {"signed-predicate", "Two's-complement signed comparison via SETL.",
         signed_predicate, sizeof(signed_predicate)/sizeof(*signed_predicate)}
    };
    const size_t kernel_count = sizeof(kernels) / sizeof(*kernels);
    const int color = isatty(STDOUT_FILENO);
    uint64_t checksum = 0;

    if (color) printf("\033[1;35m");
    puts("SINGULARITY // NATIVE EXECUTION SHOWCASE");
    if (color) printf("\033[0m");
    puts("Linux x86-64 | System V AMD64 | C11 + NASM");
    puts("validated IR -> optimizer -> machine-code emitter -> W^X -> CPU");
    puts("RW emission / RX execution / inaccessible guard pages");
    puts("Independent reference evaluator; deterministic differential corpus");

    for (size_t i = 0; i < kernel_count; ++i) {
        if (run(&kernels[i], i, kernel_count, &checksum) != 0) {
            if (color) printf("\033[1;31m");
            puts("\nSHOWCASE FAILED");
            if (color) printf("\033[0m");
            return EXIT_FAILURE;
        }
    }

    if (color) printf("\033[1;32m");
    puts("\nALL DIFFERENTIAL CHECKS PASSED");
    if (color) printf("\033[0m");
    printf("native calls executed: %zu\n", kernel_count * (VECTORS + 3u));
    printf("aggregate checksum: %016" PRIx64 "\n", checksum);
    puts("SINGULARITY: generated native code executed and checked.");
    return EXIT_SUCCESS;
}
