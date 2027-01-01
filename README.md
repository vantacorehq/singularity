# SINGULARITY

[![CI](https://github.com/vantacorehq/singularity/actions/workflows/ci.yml/badge.svg)](https://github.com/vantacorehq/singularity/actions/workflows/ci.yml) ![C / x86-64](https://img.shields.io/badge/C-x86--64-00599C) ![License: MIT](https://img.shields.io/badge/License-MIT-8A7BDA)

<p align="center">
  <img src="docs/architecture.svg" alt="Native JIT compilation pipeline" width="100%">
</p>
**A native x86-64 JIT compiler for validated integer dataflow programs.**

SINGULARITY compiles a compact stack-based intermediate representation into executable x86-64 machine code. The C runtime validates programs, optimizes postfix IR, allocates live values across a six-register cache, emits x86-64 instructions with a bounded encoder, manages executable memory, and exposes a small embedding API.

This is a native code-generation pipeline, not an instruction-set emulator. Compiled functions execute directly on the host CPU.

## Pipeline

```text
IR program
   |
   v
Structural validation
   |
   v
Constant-folding pass
   |
   v
stack-cache register allocation
   |
   v
x86-64 register instruction selection and spill-slot assignment
   |
   v
bounded machine-code emission
   |
   v
RW code mapping -> RX code mapping
   |
   v
Native function call
```

## Current target

- Linux x86-64
- System V AMD64 calling convention
- C11 runtime
- Direct x86-64 machine-code emission from the C backend
- NASM assembly for the System V ABI preservation probe
- Unsigned 64-bit integer operations
- W^X executable-memory lifecycle (never RWX)

The target is intentionally explicit. Other operating systems and ABIs require separate executable-memory and calling-convention backends.

## Supported IR

Programs are postfix instruction streams. The two input arguments are exposed as `ARG0` and `ARG1`.

| Instruction | Semantics |
|---|---|
| `PUSH_IMM n` | Push an unsigned 64-bit immediate |
| `ARG0` / `ARG1` | Push the corresponding function argument |
| `ADD`, `SUB`, `MUL` | Unsigned 64-bit arithmetic; overflow wraps modulo 2^64 |
| `XOR`, `AND`, `OR` | 64-bit bitwise operation |
| `SHL`, `SHR` | Logical shifts; shift count is masked to 0–63 |
| `ROL`, `ROR` | 64-bit rotate-left and rotate-right; count is masked to 0–63 |
| `EQ`, `ULT`, `SLT` | Equality, unsigned less-than, and signed two's-complement less-than; result is 0 or 1 |
| `NEG`, `NOT` | Two's-complement negation and bitwise complement |
| `RET` | Return the single remaining stack value |

The validator rejects unknown opcodes, stack underflow, excessive instruction or stack depth, missing returns, and trailing instructions after a return. The backend keeps up to six live values in caller-saved general-purpose registers, spills older values into a bounded stack frame, and reuses spill slots when values are reloaded. Arithmetic executes directly between allocated registers; generated functions do not use the host stack as an operand stack.

## Run the terminal showcase

On Linux x86-64, with CMake, GCC or Clang, and NASM installed, unpack the repository and run:

```sh
bash run_showcase.sh
```

The script builds the real JIT runtime, runs the correctness suite, executes three native kernels against an independent reference evaluator over 12,288 deterministic differential vectors, exports machine code for GNU objdump, and runs the checksum-verified benchmark. It exits non-zero on a failed build, test, comparison, or disassembly check.

The showcase prints generated x86-64 bytes, representative inputs and outputs, per-kernel checksums, and a final verification line. It is an executable engineering demonstration, not a prerecorded output.

On Windows, run it inside an Ubuntu WSL2 environment; the current runtime uses Linux `mmap` and the System V AMD64 ABI and is not a native Windows target. See [VIDEO_DEMO.md](docs/VIDEO_DEMO.md) for a clean recording sequence.

## Build

Requirements: CMake 3.20+, Ninja or Make, GCC or Clang, and NASM.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/singularity_example
./build/singularity_showcase
```

Run the instrumented correctness suite with GCC or Clang:

```sh
cmake -S . -B build-sanitized -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSG_ENABLE_SANITIZERS=ON
cmake --build build-sanitized --parallel
ctest --test-dir build-sanitized --output-on-failure
./build-sanitized/singularity_example
```

Export a real generated function as a raw x86-64 binary and inspect it with GNU binutils:

```sh
./build/singularity_dump_code build/generated.bin
objdump -D -b binary -m i386:x86-64 build/generated.bin
```

The exporter writes the exact byte sequence owned by the JIT handle; it does not create a second executable mapping.

Build the optional throughput benchmark with:

```sh
cmake -S . -B build-bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DSG_BUILD_BENCHMARKS=ON
cmake --build build-bench --parallel
./build-bench/singularity_benchmark
```

The benchmark warms both paths, alternates measurement order, collects 21 samples, reports p50/p99 latency and throughput for both JIT and interpreter paths, and verifies a matching checksum after every sample. The p99 is the maximum of 21 samples, so it is a local tail estimate rather than a production SLO percentile. Results are measurements, not enforced performance claims.

The example compiles and executes:

```text
(arg0 * 3) + (arg1 ^ 0x5a)
```

## Embedding

```c
#include "singularity.h"

const sg_instruction code[] = {
    { SG_ARG0, 0 },
    { SG_ARG1, 0 },
    { SG_MUL, 0 },
    { SG_RET, 0 }
};

const sg_program program = { code, sizeof(code) / sizeof(code[0]) };
sg_jit *compiled = NULL;
sg_error error;
uint64_t result = 0;

if (sg_compile(&program, &compiled, &error) == SG_OK) {
    sg_jit_call(compiled, 6, 7, &result); /* result == 42 */
    sg_jit_destroy(compiled);
}
```

The public API is declared in [include/singularity.h](include/singularity.h).

### Native code inspection

The runtime can export the exact generated byte sequence into caller-owned storage. `sg_jit_spill_slots()` reports the maximum spill-slot count selected by the register cache; zero means the compiled program remained entirely in registers. The API supports a size-query call, reports the required capacity when a destination is too small, and never exposes a writable alias to executable pages.

```c
#include <stdint.h>
#include <stdlib.h>

static int inspect_code(const sg_jit *compiled) {
    size_t required = 0;
    if (sg_jit_copy_code(compiled, NULL, 0, &required) != SG_OK ||
        required == 0) {
        return 1;
    }

    uint8_t *machine_code = malloc(required);
    if (machine_code == NULL) {
        return 1;
    }

    const sg_status status =
        sg_jit_copy_code(compiled, machine_code, required, &required);
    if (status == SG_OK) {
        /* Pass bytes to a disassembler or diagnostic pipeline. */
    }
    free(machine_code);
    return status == SG_OK ? 0 : 1;
}
```

The exported bytes are an inspection artifact; callers must not modify or execute a copied buffer as a replacement for the managed JIT handle.

## Correctness strategy

- Validation runs before optimization or code generation.
- The optimizer tracks complete postfix-expression ranges while folding constants, removing proven identities and annihilators, and lowering zero-minus-value expressions to native negation. Rewrites preserve stack shape even when either operand is a multi-instruction expression. It also recognizes structurally identical optimized subexpressions: XOR/SUB/ULT become zero, EQ becomes one, and AND/OR retain one copy of the expression. Tests verify both result equivalence and the generated code-size reduction.
- Arithmetic uses unsigned values with defined modulo-2^64 behavior.
- Tests compare native JIT results against an independent C reference evaluator.
- A deterministic 10,000-program differential corpus exercises both ABI arguments, all supported arithmetic, bitwise, shift, signed/unsigned comparison, and unary operations; generated expressions mix `ARG0`, `ARG1`, and 64-bit immediates.
- Concurrent callers execute the same immutable JIT mapping from four threads.
- A register-cached backend allocates live stack values across six caller-saved GPRs and spills excess live values into reusable frame slots. Spill frames are sized to actual maximum slot pressure, and the public API exposes the allocated spill-slot count. The backend emits arithmetic directly between registers rather than using PUSH/POP for every IR operation.
- A spill-reuse stress test repeatedly exceeds the six-register cache across 100 deep-stack batches, checking the final result against a closed-form reference.
- An assembly-level System V ABI probe seeds and verifies all six callee-saved general-purpose registers across a native JIT call.
- A second deterministic corpus compiles 1,024 programs and checks each against 15 boundary-value pairs (15,360 native/reference comparisons), with both ABI arguments present in every generated program.
- Boundary tests cover the instruction-count and virtual-stack limits.
- Dedicated cases cover arithmetic, shifts, comparisons, unary operations, argument ordering, wraparound, constant folding, nested-expression identity and annihilator rewrites, malformed IR, and stack discipline.
- CI builds with both GCC and Clang and executes the generated native code.

## Memory permissions

The runtime reserves a `PROT_NONE` region with an inaccessible guard page on each side of the code area. Only the page-aligned interior is made read/write for emission; after the instruction cache is flushed, that interior transitions to read/execute. The guard pages remain inaccessible throughout the JIT handle's lifetime. The runtime never requests a writable-and-executable mapping, and teardown releases the complete guarded reservation.

SINGULARITY is an in-process compiler/runtime component, not a sandbox. Do not treat compilation as isolation for hostile callers or as a security boundary.

## Scope

The current backend is deliberately small and concrete: integer dataflow kernels, a bounded IR, a single x86-64 ABI, and a direct native call interface. It does not claim to compile general-purpose languages. Further work should extend the IR and backend only alongside differential tests and ABI-specific verification.
