#include "singularity.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    const sg_instruction instructions[] = {
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, 1 },
        { SG_ADD, 0 },
        { SG_ARG1, 0 },
        { SG_PUSH_IMM, 2 },
        { SG_ADD, 0 },
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, 3 },
        { SG_ADD, 0 },
        { SG_ARG1, 0 },
        { SG_PUSH_IMM, 4 },
        { SG_ADD, 0 },
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, 5 },
        { SG_ADD, 0 },
        { SG_ARG1, 0 },
        { SG_PUSH_IMM, 6 },
        { SG_ADD, 0 },
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, 7 },
        { SG_ADD, 0 },
        { SG_ARG1, 0 },
        { SG_PUSH_IMM, 8 },
        { SG_ADD, 0 },
        { SG_ARG0, 0 },
        { SG_PUSH_IMM, 9 },
        { SG_ADD, 0 },
        { SG_ARG1, 0 },
        { SG_PUSH_IMM, 10 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_ADD, 0 },
        { SG_PUSH_IMM, 7 },
        { SG_MUL, 0 },
        { SG_PUSH_IMM, UINT64_C(0x5a5a5a5a5a5a5a5a) },
        { SG_XOR, 0 },
        { SG_PUSH_IMM, 3 },
        { SG_ADD, 0 },
        { SG_RET, 0 }
    };
    const sg_program program = {
        instructions, sizeof(instructions) / sizeof(instructions[0])
    };
    sg_jit *jit = NULL;
    sg_error error;
    uint8_t *bytes = NULL;
    size_t code_size = 0;
    FILE *output = NULL;
    int result = EXIT_FAILURE;

    if (argc != 2) {
        fprintf(stderr, "usage: %s <output.bin>\n", argv[0]);
        return EXIT_FAILURE;
    }

    const sg_status compile_status = sg_compile(&program, &jit, &error);
    if (compile_status != SG_OK) {
        fprintf(stderr, "JIT compilation failed: %s (%s)\n",
                error.message, sg_status_name(compile_status));
        goto cleanup;
    }

    if (sg_jit_spill_slots(jit) == 0u) {
        fprintf(stderr, "spill-heavy encoder fixture did not produce spill slots\n");
        goto cleanup;
    }

    uint64_t execution_result = 0;
    if (sg_jit_call(jit, 3, 7, &execution_result) != SG_OK ||
        execution_result != UINT64_C(0x5a5a5a5a5a5a5888)) {
        fprintf(stderr, "spill-heavy native execution mismatch: got %llu\n",
                (unsigned long long)execution_result);
        goto cleanup;
    }

    if (sg_jit_copy_code(jit, NULL, 0, &code_size) != SG_OK ||
        code_size == 0) {
        fprintf(stderr, "cannot query generated code size\n");
        goto cleanup;
    }

    bytes = malloc(code_size);
    if (bytes == NULL) {
        fprintf(stderr, "cannot allocate %zu bytes\n", code_size);
        goto cleanup;
    }

    size_t copied_size = 0;
    if (sg_jit_copy_code(jit, bytes, code_size, &copied_size) != SG_OK ||
        copied_size != code_size) {
        fprintf(stderr, "cannot export generated machine code\n");
        goto cleanup;
    }

    output = fopen(argv[1], "wb");
    if (output == NULL) {
        perror("cannot open output file");
        goto cleanup;
    }

    if (fwrite(bytes, 1, code_size, output) != code_size) {
        perror("cannot write machine-code output");
        goto cleanup;
    }
    if (fclose(output) != 0) {
        output = NULL;
        perror("cannot close machine-code output");
        goto cleanup;
    }
    output = NULL;

    printf("wrote %zu bytes of x86-64 code (%zu spill slots) to %s\n",
           code_size, sg_jit_spill_slots(jit), argv[1]);
    result = EXIT_SUCCESS;

cleanup:
    if (output != NULL) {
        (void)fclose(output);
    }
    free(bytes);
    sg_jit_destroy(jit);
    return result;
}
