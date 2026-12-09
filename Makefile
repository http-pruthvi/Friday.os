CC      := gcc
LD      := ld
NASM    := nasm

CFLAGS  := -std=gnu11 -O2 -g -Wall -Wextra -ffreestanding -fno-stack-protector \
           -fno-stack-check -fno-lto -fno-PIC -fno-PIE -m64 -march=x86-64 \
           -mno-80387 -mno-mmx -mno-sse -mno-sse2 -mno-red-zone -mgeneral-regs-only \
           -mcmodel=kernel -fno-omit-frame-pointer -Ilimine -Isrc
LDFLAGS := -nostdlib -static -z max-page-size=0x1000 -T linker.ld

UPROGS := build/user/hello.elf build/user/counter.elf build/user/spin.elf build/user/crash.elf
OBJ := $(patsubst src/%.c,build/%.o,$(wildcard src/*.c)) build/cpu.o build/userprogs.o build/wfonts.o build/buildid.o

UCFLAGS := -std=gnu11 -O2 -ffreestanding -fno-pic -fno-pie -fno-stack-protector \
           -mno-red-zone -mgeneral-regs-only -Iuser

OVMF ?= $(firstword $(wildcard /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/ovmf/OVMF.fd))

.PHONY: all clean run image vdi FORCE

all: image

FORCE:

# build id (git commit, "-dirty" if tracked files changed) compiled into the kernel: shown by the Terminal `diag` command
build/buildid.c: FORCE
	@mkdir -p build
	@printf 'const char *build_id = "%s";\n' "$$(git rev-parse --short HEAD 2>/dev/null || echo unknown)$$(git diff --quiet 2>/dev/null || echo -dirty)" > build/buildid.tmp
	@cmp -s build/buildid.tmp build/buildid.c || cp build/buildid.tmp build/buildid.c
build/buildid.o: build/buildid.c
	$(CC) $(CFLAGS) -c $< -o $@

build/%.o: src/%.c src/kernel.h
	@mkdir -p build
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

build/user/%.elf: user/%.c user/ulib.h user/user.ld
	@mkdir -p build/user
	$(CC) $(UCFLAGS) -c user/$*.c -o build/user/$*.o
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T user/user.ld build/user/$*.o -o $@

build/userprogs.o: src/userprogs.asm $(UPROGS)
	@mkdir -p build
	$(NASM) -f elf64 $< -o $@

build/wfonts.o: src/wfonts.S src/wfonts.bin
	@mkdir -p build
	$(CC) -c src/wfonts.S -o $@

build/%.o: src/%.asm
	@mkdir -p build
	$(NASM) -f elf64 $< -o $@

build/kernel.elf: $(OBJ) linker.ld
	$(LD) $(LDFLAGS) $(OBJ) -o $@

# Disk image: GPT + one FAT32 EFI System Partition holding Limine, the kernel and some files
IMG_MB     := 128
PART_START := 2048
PART_SECT  := $(shell echo $$(( $(IMG_MB) * 2048 - 2048 - 2048 )))
OFFSET     := $(shell echo $$(( $(PART_START) * 512 )))

build/KSYMS.TXT: build/kernel.elf
	nm -n build/kernel.elf | awk '$$2 == "T" || $$2 == "t" { print $$1, $$3 }' > $@

build/friday.img: build/KSYMS.TXT build/kernel.elf limine.conf $(UPROGS) disk/README.TXT disk/CA.PEM disk/APPS.TXT disk/PKGS.TXT $(wildcard disk/PICS/*) $(wildcard disk/BIN/*) $(wildcard disk/LIB/*) $(shell find disk/PY disk/U -type f 2>/dev/null) $(wildcard disk/MUSIC/*.WAV) tools/mkgpt.py
	dd if=/dev/zero of=$@ bs=1M count=$(IMG_MB) status=none
	python3 tools/mkgpt.py $@ $(PART_START) $(PART_SECT)
	mkfs.fat -F 32 --offset $(PART_START) $@ $$(( $(PART_SECT) / 2 )) >/dev/null
	mmd -i $@@@$(OFFSET) ::/EFI ::/EFI/BOOT ::/boot ::/BIN ::/PICS ::/MUSIC ::/LIB
	mcopy -i $@@@$(OFFSET) limine/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $@@@$(OFFSET) limine.conf ::/limine.conf
	mcopy -i $@@@$(OFFSET) build/kernel.elf ::/boot/kernel.elf
	mcopy -i $@@@$(OFFSET) build/KSYMS.TXT ::/KSYMS.TXT
	mcopy -i $@@@$(OFFSET) $(UPROGS) ::/BIN/
	mcopy -i $@@@$(OFFSET) disk/BIN/* ::/BIN/
	mcopy -i $@@@$(OFFSET) disk/README.TXT ::/README.TXT
	mcopy -i $@@@$(OFFSET) disk/CA.PEM ::/CA.PEM
	mcopy -i $@@@$(OFFSET) disk/APPS.TXT ::/APPS.TXT
	mcopy -i $@@@$(OFFSET) disk/PKGS.TXT ::/PKGS.TXT
	mcopy -i $@@@$(OFFSET) disk/PICS/* ::/PICS/
	mcopy -i $@@@$(OFFSET) disk/LIB/* ::/LIB/
	mcopy -s -i $@@@$(OFFSET) disk/PY ::/
	mcopy -s -i $@@@$(OFFSET) disk/U ::/
	mcopy -i $@@@$(OFFSET) disk/MUSIC/*.WAV ::/MUSIC/

image: build/friday.img

vdi: image
	qemu-img convert -f raw -O vdi build/friday.img build/friday.vdi

# -device usb-tablet is NOT used: we want the real PS/2 mouse path
run: image
	qemu-system-x86_64 -machine q35 -m 256M \
	  -drive if=pflash,format=raw,readonly=on,file=$(OVMF) \
	  -drive format=raw,file=build/friday.img \
	  -serial stdio

# automated tests: boots the image in QEMU and checks Terminal output (see tests/run_tests.py)
test: image
	gcc -O1 -o /tmp/friday-jpeg-host tests/jpeg/host_decode.c src/image.c && python3 tests/jpeg/compare.py
	python3 tests/run_tests.py

clean:
	rm -rf build

-include $(wildcard build/*.d)
