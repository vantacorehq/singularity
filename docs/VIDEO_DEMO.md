# Recording the SINGULARITY terminal demo

This recording should show the real build and execution path from a clean checkout. Do not replace the terminal output with edited or pre-recorded results.

## Before recording

- Use Linux x86-64, or Ubuntu under WSL2 on Windows.
- Install CMake, GCC or Clang, NASM, and GNU binutils.
- Download and unpack the repository.
- Open a terminal in the extracted `singularity` directory.
- Use a readable terminal font and a window wide enough to keep the machine-code byte lines visible.

## One-command run

```sh
clear
bash run_showcase.sh
```

The runner builds the project, executes the test suite, compiles and calls three native kernels, compares 12,288 deterministic JIT results against an independent reference evaluator, exports machine code, disassembles it with GNU objdump, and runs the checksum-verified benchmark.

## Suggested 60–90 second structure

1. Show the repository name and the command `bash run_showcase.sh`.
2. Show CMake compiling the C runtime and NASM emitter.
3. Show the three kernels: `multiply-accumulate`, `bit-mix`, and `unsigned-predicate`.
4. Pause on the generated x86-64 bytes and the `4096/4096` differential result for each kernel.
5. Show GNU objdump output and the benchmark's median/range measurements.
6. End on the final `SINGULARITY: BUILD, TESTS, NATIVE EXECUTION AND DISASSEMBLY PASSED.` line.

Keep the full terminal run available in the repository or recording description so viewers can reproduce it. Report benchmark numbers only with the machine, compiler, and build configuration that produced them.
