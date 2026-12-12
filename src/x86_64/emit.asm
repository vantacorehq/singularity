BITS 64
DEFAULT REL

SECTION .text

; Each routine appends a fixed instruction sequence at RDI and returns
; the first byte after the emitted sequence in RAX.
; The C backend reserves a checked upper bound before calling these routines.

global sg_emit_endbr64
global sg_emit_mov_rax_imm64
global sg_emit_push_rax
global sg_emit_pop_rax
global sg_emit_pop_r10
global sg_emit_mov_rax_rdi
global sg_emit_mov_rax_rsi
global sg_emit_add_rax_r10
global sg_emit_sub_rax_r10
global sg_emit_imul_rax_r10
global sg_emit_xor_rax_r10
global sg_emit_and_rax_r10
global sg_emit_or_rax_r10
global sg_emit_mov_rcx_r10
global sg_emit_shl_rax_cl
global sg_emit_shr_rax_cl
global sg_emit_cmp_rax_r10
global sg_emit_sete_al
global sg_emit_setb_al
global sg_emit_movzx_rax_al
global sg_emit_neg_rax
global sg_emit_not_rax
global sg_emit_ret

sg_emit_endbr64:
    mov dword [rdi], 0xFA1E0FF3
    lea rax, [rdi + 4]
    ret

sg_emit_mov_rax_imm64:
    mov byte [rdi], 0x48
    mov byte [rdi + 1], 0xB8
    mov [rdi + 2], rsi
    lea rax, [rdi + 10]
    ret

sg_emit_push_rax:
    mov byte [rdi], 0x50
    lea rax, [rdi + 1]
    ret

sg_emit_pop_rax:
    mov byte [rdi], 0x58
    lea rax, [rdi + 1]
    ret

sg_emit_pop_r10:
    mov byte [rdi], 0x41
    mov byte [rdi + 1], 0x5A
    lea rax, [rdi + 2]
    ret

sg_emit_mov_rax_rdi:
    mov byte [rdi], 0x48
    mov byte [rdi + 1], 0x89
    mov byte [rdi + 2], 0xF8
    lea rax, [rdi + 3]
    ret

sg_emit_mov_rax_rsi:
    mov byte [rdi], 0x48
    mov byte [rdi + 1], 0x89
    mov byte [rdi + 2], 0xF0
    lea rax, [rdi + 3]
    ret

sg_emit_add_rax_r10:
    mov byte [rdi], 0x4C
    mov byte [rdi + 1], 0x01
    mov byte [rdi + 2], 0xD0
    lea rax, [rdi + 3]
    ret

sg_emit_sub_rax_r10:
    mov byte [rdi], 0x4C
    mov byte [rdi + 1], 0x29
    mov byte [rdi + 2], 0xD0
    lea rax, [rdi + 3]
    ret

sg_emit_imul_rax_r10:
    mov byte [rdi], 0x49
    mov byte [rdi + 1], 0x0F
    mov byte [rdi + 2], 0xAF
    mov byte [rdi + 3], 0xC2
    lea rax, [rdi + 4]
    ret

sg_emit_xor_rax_r10:
    mov byte [rdi], 0x4C
    mov byte [rdi + 1], 0x31
    mov byte [rdi + 2], 0xD0
    lea rax, [rdi + 3]
    ret

sg_emit_and_rax_r10:
    mov byte [rdi], 0x4C
    mov byte [rdi + 1], 0x21
    mov byte [rdi + 2], 0xD0
    lea rax, [rdi + 3]
    ret

sg_emit_or_rax_r10:
    mov byte [rdi], 0x4C
    mov byte [rdi + 1], 0x09
    mov byte [rdi + 2], 0xD0
    lea rax, [rdi + 3]
    ret

sg_emit_mov_rcx_r10:
    mov byte [rdi], 0x4C
    mov byte [rdi + 1], 0x89
    mov byte [rdi + 2], 0xD1
    lea rax, [rdi + 3]
    ret

sg_emit_shl_rax_cl:
    mov byte [rdi], 0x48
    mov byte [rdi + 1], 0xD3
    mov byte [rdi + 2], 0xE0
    lea rax, [rdi + 3]
    ret

sg_emit_shr_rax_cl:
    mov byte [rdi], 0x48
    mov byte [rdi + 1], 0xD3
    mov byte [rdi + 2], 0xE8
    lea rax, [rdi + 3]
    ret

sg_emit_cmp_rax_r10:
    mov byte [rdi], 0x4C
    mov byte [rdi + 1], 0x39
    mov byte [rdi + 2], 0xD0
    lea rax, [rdi + 3]
    ret

sg_emit_sete_al:
    mov byte [rdi], 0x0F
    mov byte [rdi + 1], 0x94
    mov byte [rdi + 2], 0xC0
    lea rax, [rdi + 3]
    ret

sg_emit_setb_al:
    mov byte [rdi], 0x0F
    mov byte [rdi + 1], 0x92
    mov byte [rdi + 2], 0xC0
    lea rax, [rdi + 3]
    ret

sg_emit_movzx_rax_al:
    mov byte [rdi], 0x48
    mov byte [rdi + 1], 0x0F
    mov byte [rdi + 2], 0xB6
    mov byte [rdi + 3], 0xC0
    lea rax, [rdi + 4]
    ret

sg_emit_neg_rax:
    mov byte [rdi], 0x48
    mov byte [rdi + 1], 0xF7
    mov byte [rdi + 2], 0xD8
    lea rax, [rdi + 3]
    ret

sg_emit_not_rax:
    mov byte [rdi], 0x48
    mov byte [rdi + 1], 0xF7
    mov byte [rdi + 2], 0xD0
    lea rax, [rdi + 3]
    ret

sg_emit_ret:
    mov byte [rdi], 0xC3
    lea rax, [rdi + 1]
    ret

SECTION .note.GNU-stack noalloc noexec nowrite progbits
