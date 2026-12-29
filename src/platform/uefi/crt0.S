/* Entry point of the UEFI port.
 *
 * The firmware calls _start with the Microsoft x64 convention: the image
 * handle in %rcx, the system table in %rdx, and %rdi, %rsi and xmm6-15 among
 * the registers it expects back unchanged. The image is position-independent
 * and loaded anywhere, so before anything touches a global through the GOT
 * the image applies its own relocations (od_uefi_relocate, reloc.c, the
 * System V convention). Then it tail-calls od_uefi_main, which is declared
 * ms_abi in C so the compiler saves what the firmware's convention needs. */
    .text
    .globl _start
    .type _start, @function
_start:
    subq  $8, %rsp              /* entry %rsp is 8 mod 16; now 0 */
    pushq %rcx
    pushq %rdx
    pushq %rdi                  /* callee-saved for the firmware, */
    pushq %rsi                  /* scratch for System V code      */
    leaq  ImageBase(%rip), %rdi
    leaq  _DYNAMIC(%rip), %rsi
    call  od_uefi_relocate
    popq  %rsi
    popq  %rdi
    popq  %rdx
    popq  %rcx
    addq  $8, %rsp
    jmp   od_uefi_main

/* int od_uefi_call_on_stack(int (*fn)(void*), void* arg, void* top)
 * Runs fn(arg) on another stack (System V on both sides). The firmware's own
 * stack is 128 KiB on OVMF, which the game outgrows; this one is the size
 * entry.c allocates. */
    .globl od_uefi_call_on_stack
    .type od_uefi_call_on_stack, @function
od_uefi_call_on_stack:
    pushq %rbp
    movq  %rsp, %rbp
    movq  %rdx, %rsp
    andq  $-16, %rsp
    movq  %rdi, %rax
    movq  %rsi, %rdi
    call  *%rax
    movq  %rbp, %rsp
    popq  %rbp
    ret

/* The PE loader wants a relocation directory. This one block relocates a
 * dummy word: the real relocations were applied above, from the ELF ones. */
    .data
od_uefi_reloc_dummy:
    .long 0
    .section .reloc, "a"
od_uefi_reloc_block:
    .long od_uefi_reloc_dummy - od_uefi_reloc_block
    .long 10
    .word 0

    .section .note.GNU-stack, "", @progbits
