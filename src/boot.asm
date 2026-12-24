; cnode boot and low-level entry/exit.
;   - Multiboot1 header and entry to kmain
;   - GDT / IDT / TSS loaders
;   - interrupt and system-call stubs (every trap from ring 1 or ring 2 lands here)
;   - ctxEnter / ctxLeave: drop into an environment and come back to the hypervisor
;   - M's image (build/m.bin), the environment image (build/user.bin) and the vCPC program
;     (build/vcpc.bin), carried as data   ; <--- CHANGED
; qemu-system-i386 -kernel loads this directly (32-bit protected mode, paging off).

MBALIGN  equ 1 << 0
MEMINFO  equ 1 << 1
MBFLAGS  equ MBALIGN | MEMINFO
MBMAGIC  equ 0x1BADB002
MBCHECK  equ -(MBMAGIC + MBFLAGS)

section .multiboot
align 4
	dd MBMAGIC
	dd MBFLAGS
	dd MBCHECK

section .bss
align 16
stack_bottom:
	resb 65536
stack_top:
trap_stack_bottom:
	resb 16384
global g_byTrapStackTop
g_byTrapStackTop:
g_intResumeEsp:
	resd 1

section .rodata
global g_byMImage
global g_byMImageEnd
global g_byUserImage
global g_byUserImageEnd
align 16
g_byMImage:
	incbin "build/m.bin"
g_byMImageEnd:
align 16
g_byUserImage:
	incbin "build/user.bin"
g_byUserImageEnd:
global g_byNImage                   ; <--- NEW (N: build/n.bin)
global g_byNImageEnd                ; <--- NEW
align 16                            ; <--- NEW
g_byNImage:                         ; <--- NEW
	incbin "build/n.bin"            ; <--- NEW
g_byNImageEnd:                      ; <--- NEW
global g_byVcpcImage                ; <--- NEW (the vCPC program: build/vcpc.bin)
global g_byVcpcImageEnd             ; <--- NEW
align 16                            ; <--- NEW
g_byVcpcImage:                      ; <--- NEW
	incbin "build/vcpc.bin"         ; <--- NEW
g_byVcpcImageEnd:                   ; <--- NEW

global g_arrIsrStub
global g_intIsrSyscall
align 4
g_arrIsrStub:
%assign intN 0
%rep 32
	dd isr %+ intN
%assign intN intN + 1
%endrep
g_intIsrSyscall:
	dd isr128
global g_intIsrMReturn
g_intIsrMReturn:
	dd isr129
global g_arrIrqStub                 ; <--- NEW (the 16 hardware interrupts, at vectors 32 to 47)
g_arrIrqStub:                       ; <--- NEW
%assign intN 32                     ; <--- NEW
%rep 16                             ; <--- NEW
	dd isr %+ intN                  ; <--- NEW
%assign intN intN + 1               ; <--- NEW
%endrep                             ; <--- NEW

section .text
global _start
global ctxEnter
global ctxLeave
global gdtFlush
global idtLoad
global tssLoad
extern kmain
extern trapHandler

_start:
	mov esp, stack_top
	push ebx                ; Multiboot info pointer
	push eax                ; Multiboot magic
	call kmain
.hang:
	cli
	hlt
	jmp .hang

; void ctxEnter(TrapFrame *objFrame_a) - leave the hypervisor, run an environment.
; Returns (through ctxLeave) when the environment, or M serving it, traps.
ctxEnter:
	push ebp
	push ebx
	push esi
	push edi
	mov [g_intResumeEsp], esp
	mov esp, [esp + 20]
	pop gs
	pop fs
	pop es
	pop ds
	popad
	add esp, 8
	iretd

; void ctxLeave(void) - resume the hypervisor where it called ctxEnter.
ctxLeave:
	mov esp, [g_intResumeEsp]
	pop edi
	pop esi
	pop ebx
	pop ebp
	ret

; void gdtFlush(void *objPointer_a)
gdtFlush:
	mov eax, [esp + 4]
	lgdt [eax]
	mov ax, 0x10
	mov ds, ax
	mov es, ax
	mov fs, ax
	mov gs, ax
	mov ss, ax
	jmp 0x08:.flush
.flush:
	ret

; void idtLoad(void *objPointer_a)
idtLoad:
	mov eax, [esp + 4]
	lidt [eax]
	ret

; void tssLoad(void)
tssLoad:
	mov ax, 0x38
	ltr ax
	ret

%macro ISR_NOERR 1
isr%1:
	push dword 0
	push dword %1
	jmp isrCommon
%endmacro

%macro ISR_ERR 1
isr%1:
	push dword %1
	jmp isrCommon
%endmacro

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31
%assign intN 32                     ; <--- NEW (hardware interrupts 0 to 15)
%rep 16                             ; <--- NEW
ISR_NOERR intN                      ; <--- NEW
%assign intN intN + 1               ; <--- NEW
%endrep                             ; <--- NEW
ISR_NOERR 128
ISR_NOERR 129

isrCommon:
	pushad
	push ds
	push es
	push fs
	push gs
	mov ax, 0x10
	mov ds, ax
	mov es, ax
	mov fs, ax
	mov gs, ax
	push esp
	call trapHandler
	add esp, 4
	pop gs
	pop fs
	pop es
	pop ds
	popad
	add esp, 8
	iretd

section .note.GNU-stack noalloc noexec nowrite progbits
