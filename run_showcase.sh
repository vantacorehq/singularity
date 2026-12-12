#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

fail() {
    printf 'error: %s\n' "$*" >&2
    exit 1
}

[[ "$(uname -s)" == "Linux" ]] || fail "SINGULARITY currently targets Linux."
[[ "$(uname -m)" == "x86_64" ]] || fail "SINGULARITY currently targets x86-64."

for tool in cmake cc nasm objdump; do
    command -v "$tool" >/dev/null 2>&1 || fail "missing required tool: $tool"
done

BUILD_DIR="${BUILD_DIR:-build}"

printf '\n== SINGULARITY: reproducible native execution ==\n'
printf 'source: %s\nbuild:  %s\n\n' "$ROOT" "$BUILD_DIR"

cmake -S . -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DSG_BUILD_BENCHMARKS=ON

cmake --build "$BUILD_DIR" --parallel
ctest --test-dir "$BUILD_DIR" --output-on-failure

printf '\n== Native compiler showcase ==\n'
"$BUILD_DIR/singularity_showcase"

printf '\n== Machine-code export and disassembly ==\n'
"$BUILD_DIR/singularity_dump_code" "$BUILD_DIR/singularity-code.bin"
objdump -D -b binary -m i386:x86-64 "$BUILD_DIR/singularity-code.bin" \
    > "$BUILD_DIR/disassembly.txt"
grep -q 'endbr64' "$BUILD_DIR/disassembly.txt"
grep -q 'ret' "$BUILD_DIR/disassembly.txt"
grep -Eq '\\bimul[q]?\\b' "$BUILD_DIR/disassembly.txt"
grep -Eq '\\bxor[q]?\\b' "$BUILD_DIR/disassembly.txt"
grep -Eq '\\badd[q]?\\b' "$BUILD_DIR/disassembly.txt"
grep -q '%r8' "$BUILD_DIR/disassembly.txt"
grep -q '(%rsp)' "$BUILD_DIR/disassembly.txt"
sed -n '1,32p' "$BUILD_DIR/disassembly.txt"

printf '\n== Checksum-verified benchmark ==\n'
"$BUILD_DIR/singularity_benchmark"

printf '\nSINGULARITY: BUILD, TESTS, NATIVE EXECUTION AND DISASSEMBLY PASSED.\n'
