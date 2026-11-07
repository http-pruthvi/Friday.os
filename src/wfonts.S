    .section .rodata
    .balign 16
    .global wfonts_blob
wfonts_blob:
    .incbin "src/wfonts.bin"
    .global wfonts_blob_end
wfonts_blob_end:
    .section .note.GNU-stack,"",@progbits
