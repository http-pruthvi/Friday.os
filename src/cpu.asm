; cpu.asm - GDT reload, exceptions, IRQs, syscalls, context switch (x86_64, NASM)
bits 64

global gdt_load
global irq0_stub
global irq1_stub
global irq12_stub
global irq3_stub
global isr_syscall
global syscall_entry
global sc_kstack
extern lsyscall_c
global exc_stub_table
global switch_to
global thread_trampoline
global jump_user
global jump_regs
extern exception_handler
extern pf_try
extern timer_irq_c
extern kbd_irq_c
extern mouse_irq_c
extern friday_irq_c
extern syscall_c
extern sched_exit_current

section .text

; void gdt_load(void *gdtr)
gdt_load:
    lgdt [rdi]
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    pop rax                 ; return address
    push qword 0x08         ; new CS
    push rax
    retfq                   ; far return reloads CS

; ---------------- exceptions (vectors 0-31) ----------------
; Uniform frame for the C handler: [vector][error code][rip][cs][rflags][rsp][ss]
%macro EXC_ERR 1            ; CPU already pushed an error code
exc_stub_%1:
    push qword %1
    jmp exc_common
%endmacro

%macro EXC_NOERR 1
exc_stub_%1:
    push qword 0            ; fake error code
    push qword %1
    jmp exc_common
%endmacro

; Page fault (14): a copy-on-write fault is repaired in place and the program continues, so unlike the other
; exceptions this stub saves every register the faulting code may be using. Anything else falls into exc_common.
exc_stub_14:
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push rbp
    mov rdi, [rsp + 80]         ; error code (9 saved regs + rbp = 80 bytes)
    mov rsi, cr2
    mov rbp, rsp
    and rsp, -16
    cld
    call pf_try
    mov rsp, rbp
    pop rbp
    test eax, eax
    jz .not_cow
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    add rsp, 8                  ; drop the error code
    iretq
.not_cow:
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    push qword 14
    jmp exc_common

%assign i 0
%rep 32
%if i == 14
%elif (i == 8) || ((i >= 10) && (i <= 14)) || (i == 17) || (i == 21) || (i == 29) || (i == 30)
    EXC_ERR i
%else
    EXC_NOERR i
%endif
%assign i i+1
%endrep

exc_common:
    cld
    mov rdi, [rsp]          ; vector number
    mov rsi, rsp            ; pointer to the frame
    and rsp, -16
    call exception_handler  ; never returns
.hang:
    cli
    hlt
    jmp .hang

; ---------------- hardware IRQs ----------------
; CPU frame (40 bytes) + 9 pushes (72 bytes) = 112 -> RSP is 16-byte aligned at the call.
%macro IRQSTUB 2
%1:
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    call %2
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    iretq
%endmacro

IRQSTUB irq0_stub,  timer_irq_c
IRQSTUB irq1_stub,  kbd_irq_c
IRQSTUB irq12_stub, mouse_irq_c
IRQSTUB irq3_stub,  friday_irq_c

; ---------------- system call gate (int 0x80) ----------------
; 40-byte CPU frame + 15 pushes (120 bytes) = 160 -> aligned at the call.
isr_syscall:
    cld
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp            ; struct regs *
    call syscall_c
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    iretq

; ---------------- Linux `syscall` instruction entry ----------------
; On entry: rcx = user rip, r11 = user rflags, rsp = user stack, IF cleared (SFMASK). Single CPU, so the
; user rsp is parked in a global just long enough to switch to this thread's kernel stack.
syscall_entry:
    mov [rel sc_ursp], rsp
    mov rsp, [rel sc_kstack]
    push qword 0x1B
    push qword [rel sc_ursp]
    push r11
    push qword 0x23
    push rcx
    cld
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp
    call lsyscall_c
    cli
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    pop rcx                 ; rip
    add rsp, 8              ; cs
    pop r11                 ; rflags
    pop rsp                 ; user rsp (ss stays behind on the kernel stack)
    o64 sysret

section .bss
sc_ursp:   resq 1
sc_kstack: resq 1
section .text

; ---------------- context switch ----------------
; void switch_to(uint64_t *old_rsp, uint64_t new_rsp)
switch_to:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [rdi], rsp
    mov rsp, rsi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

; first code a new thread runs: r12 = entry function, r13 = argument
thread_trampoline:
    sti
    and rsp, -16
    mov rdi, r13
    call r12
    call sched_exit_current

; void jump_user(uint64_t rip, uint64_t rsp) - drop to ring 3
jump_user:
    cli
    mov ax, 0x1B            ; user data selector (RPL 3)
    mov ds, ax
    mov es, ax
    push qword 0x1B         ; SS
    push rsi                ; RSP
    push qword 0x202        ; RFLAGS (IF set)
    push qword 0x23         ; CS (user code, RPL 3)
    push rdi                ; RIP
    xor eax, eax            ; clean register state (rdx = rtld_fini must be 0 for static glibc)
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    xor edi, edi
    xor ebp, ebp
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq

; void jump_regs(struct regs *r) - resume user mode from a saved syscall frame (fork child, rax = 0)
jump_regs:
    cli
    mov ax, 0x1B
    mov ds, ax
    mov es, ax
    mov rsp, rdi
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    xor eax, eax
    add rsp, 8              ; skip the saved rax slot (fork child gets rax = 0)
    iretq

section .rodata
align 8
exc_stub_table:
%assign i 0
%rep 32
    dq exc_stub_%+i
%assign i i+1
%endrep

section .note.GNU-stack noalloc noexec nowrite progbits
