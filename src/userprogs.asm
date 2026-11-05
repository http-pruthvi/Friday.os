; embeds the user-mode ELF programs into the kernel image
section .rodata
global hello_elf, hello_elf_end
global counter_elf, counter_elf_end
global spin_elf, spin_elf_end
global crash_elf, crash_elf_end
align 16
hello_elf:   incbin "build/user/hello.elf"
hello_elf_end:
align 16
counter_elf: incbin "build/user/counter.elf"
counter_elf_end:
align 16
spin_elf:    incbin "build/user/spin.elf"
spin_elf_end:
align 16
crash_elf:   incbin "build/user/crash.elf"
crash_elf_end:
section .note.GNU-stack noalloc noexec nowrite progbits
