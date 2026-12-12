BITS 64
DEFAULT REL

SECTION .text

extern sg_jit_call
global sg_test_call_preserving_callee_saved

; uint64_t probe(const sg_jit *, uint64_t, uint64_t, uint64_t *);
; Returns zero only when the generated call preserves every SysV
; callee-saved general-purpose register and sg_jit_call succeeds.
sg_test_call_preserving_callee_saved:
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    sub rsp, 40

    mov [rsp + 0], rdi
    mov [rsp + 8], rsi
    mov [rsp + 16], rdx
    mov [rsp + 24], rcx

    mov rbx, 0x13579BDF2468ACE0
    mov rbp, 0x2468ACE013579BDF
    mov r12, 0x1122334455667788
    mov r13, 0x8877665544332211
    mov r14, 0xA5A55A5AF0F00F0F
    mov r15, 0x0F0FF0F05A5AA5A5

    mov rdi, [rsp + 0]
    mov rsi, [rsp + 8]
    mov rdx, [rsp + 16]
    mov rcx, [rsp + 24]
    call sg_jit_call wrt ..plt
    mov [rsp + 32], rax

    xor eax, eax
%macro CHECK_REGISTER 3
    mov r10, %2
    cmp %1, r10
    je %%preserved
    or eax, %3
%%preserved:
%endmacro

    CHECK_REGISTER rbx, 0x13579BDF2468ACE0, 1
    CHECK_REGISTER rbp, 0x2468ACE013579BDF, 2
    CHECK_REGISTER r12, 0x1122334455667788, 4
    CHECK_REGISTER r13, 0x8877665544332211, 8
    CHECK_REGISTER r14, 0xA5A55A5AF0F00F0F, 16
    CHECK_REGISTER r15, 0x0F0FF0F05A5AA5A5, 32

    cmp qword [rsp + 32], 0
    je .status_ok
    or eax, 64
.status_ok:
    add rsp, 40
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret

SECTION .note.GNU-stack noalloc noexec nowrite progbits
