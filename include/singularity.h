#ifndef SINGULARITY_H
#define SINGULARITY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SG_MAX_INSTRUCTIONS 4096u
#define SG_MAX_STACK_DEPTH 512u

typedef enum sg_opcode {
    SG_PUSH_IMM = 1,
    SG_ARG0,
    SG_ARG1,
    SG_ADD,
    SG_SUB,
    SG_MUL,
    SG_XOR,
    SG_AND,
    SG_OR,
    SG_SHL,
    SG_SHR,
    SG_EQ,
    SG_ULT,
    SG_NEG,
    SG_NOT,
    SG_RET,
    SG_SLT,
    SG_ROL,
    SG_ROR
} sg_opcode;

typedef struct sg_instruction {
    uint8_t opcode;
    uint64_t immediate;
} sg_instruction;

typedef struct sg_program {
    const sg_instruction *instructions;
    size_t count;
} sg_program;

typedef struct sg_jit sg_jit;

typedef enum sg_status {
    SG_OK = 0,
    SG_INVALID_ARGUMENT,
    SG_INVALID_PROGRAM,
    SG_PROGRAM_TOO_LARGE,
    SG_OUT_OF_MEMORY,
    SG_SYSTEM_ERROR,
    SG_BUFFER_TOO_SMALL
} sg_status;

typedef struct sg_error {
    sg_status code;
    size_t instruction_index;
    char message[160];
} sg_error;

/*
 * Compile a validated stack-IR program into native x86-64 machine code.
 * The returned code mapping transitions from writable to executable; it is
 * never simultaneously writable and executable.
 */
sg_status sg_compile(const sg_program *program, sg_jit **out, sg_error *error);

/*
 * Execute the compiled function with two unsigned 64-bit arguments.
 * Calls may run concurrently; destroy the handle only after all calls return.
 */
sg_status sg_jit_call(const sg_jit *jit, uint64_t arg0, uint64_t arg1,
                      uint64_t *result);

/* Release executable memory and the JIT handle. */
void sg_jit_destroy(sg_jit *jit);

/* Return the number of machine-code bytes generated. */
size_t sg_jit_code_size(const sg_jit *jit);

/* Return the maximum number of spill slots assigned by the register cache. */
size_t sg_jit_spill_slots(const sg_jit *jit);

/*
 * Copy the generated machine code into caller-owned storage.
 * A NULL buffer with zero capacity queries the required size. On
 * SG_BUFFER_TOO_SMALL, required_size is still populated.
 */
sg_status sg_jit_copy_code(const sg_jit *jit, uint8_t *buffer,
                            size_t capacity, size_t *required_size);

/* Return a stable human-readable status name. */
const char *sg_status_name(sg_status status);

#ifdef __cplusplus
}
#endif

#endif
