#include "singularity.h"

#include <inttypes.h>
#include <stdio.h>

int main(void) {
    /*
     * Compile: (arg0 * 3) + (arg1 ^ 0x5a)
     * The resulting function is native x86-64 machine code.
     */
    const sg_instruction instructions[] = {
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, 3 },
        { SG_MUL, 0 },
        { SG_ARG1, 0 },
        { SG_PUSH_IMM, UINT64_C(0x5a) },
        { SG_XOR, 0 },
        { SG_ADD, 0 },
        { SG_RET, 0 }
    };
    const sg_program program = {
        instructions,
        sizeof(instructions) / sizeof(instructions[0])
    };
    sg_jit *jit = NULL;
    sg_error error;
    uint64_t result = 0;
    const sg_status status = sg_compile(&program, &jit, &error);

    if (status != SG_OK) {
        fprintf(stderr, "compile error at instruction %zu: %s\n",
                error.instruction_index, error.message);
        return 1;
    }

    if (sg_jit_call(jit, 11, 7, &result) != SG_OK) {
        fputs("native execution failed\n", stderr);
        sg_jit_destroy(jit);
        return 1;
    }

    printf("result: %" PRIu64 "\n", result);
    printf("generated machine code: %zu bytes\n", sg_jit_code_size(jit));
    sg_jit_destroy(jit);
    return 0;
}
