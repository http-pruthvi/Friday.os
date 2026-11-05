# Friday OS (64-bit, mouse-first)

x86_64 kernel in C + NASM, booted by Limine over UEFI. Version 0.5: NextKDE-inspired glass desktop (dock, widgets, launcher), memory manager,
window manager, Terminal/Files/Notepad/Paint/Tasks/About apps, preemptive scheduler, user-mode ELF programs,
AHCI + FAT32 storage.

## Build & run (WSL / Ubuntu)
    sudo apt install build-essential nasm qemu-system-x86 ovmf mtools dosfstools
    make run          # boots in QEMU; serial log in the terminal

Limine files used: limine/BOOTX64.EFI and limine/limine.h (v8.x-binary branch).

## Layout
    src/cpu.asm   GDT reload, exception stubs, IRQ12 stub
    src/idt.c     GDT/IDT/PIC setup
    src/mouse.c   PS/2 controller + 3-byte packet decoder
    src/gfx.c     framebuffer primitives
    src/kernel.c  Limine requests, serial, cursor, mini desktop

## VirtualBox
1. Make a new VM: Type *Other*, Version *Other/Unknown (64-bit)*, 512 MB RAM.
2. System > Motherboard: tick **Enable EFI (special OSes only)**.
3. System > Pointing Device: choose **PS/2 Mouse** (not USB Tablet).
4. Storage: the disk is SATA/AHCI. Attach `build/friday.vdi` (made by `make vdi`, or use the one provided) as the disk.
5. Start the VM. Click inside the window to capture the mouse; Right Ctrl releases it.
If it drops to the EFI shell, type `fs0:\EFI\BOOT\BOOTX64.EFI`.

See ROADMAP.md for the full feature plan.

## Writing user programs
Add `user/yourprog.c` (see `user/hello.c` and `user/ulib.h`), then add it to `UPROGS` in the
Makefile, to `src/userprogs.asm` and to the table in `src/proc.c`. It appears as a button in Tasks.


## Friday voice bridge (COM2)
The kernel listens on COM2 (115200 8N1, IRQ3) for 4-byte packets `AA 55 CMD ARG` (CMD 1 launch app, 2 close
front window, 3 launcher, 4 text (ARG = length, then ASCII), 5 ping, 6 minimize; 7/8 reboot/shutdown need ARG A5).
Every accepted packet gets a PC-speaker chime and a `06` reply. Speech/intent runs on the host:

    python tools/friday_bridge.py --pipe \\.\pipe\os_friday        # Windows + VirtualBox
    python tools/friday_bridge.py --unix /tmp/friday.sock --voice    # Linux, microphone
    python tools/friday_bridge.py --unix /tmp/friday.sock --say "open breakout"

VirtualBox: VM > Settings > Serial Ports > Port 2: enable, IRQ 3, I/O 0x2F8, mode *Host Pipe*,
path `\\.\pipe\os_friday`, tick *Create Pipe*. Measured in QEMU: phrase -> ack in about 1-3 ms.

## Desktop
Depth wallpaper (big clock behind the mountain ridge, toggle in Settings), glass widgets, notifications,
dock with 9 apps (Terminal, Files, Notepad, Photos, Paint, Breakout, Tasks, Settings, About), launcher.

## Sound
Intel AC97 (VirtualBox: Settings > Audio > Audio Controller **ICH AC97**, enable audio output; QEMU: `-device AC97`).
The Music app plays three built-in chiptune tunes (Ode to Joy, Fur Elise, an original "Mouse Run") and any 16-bit PCM
`.WAV` in `/MUSIC` (mono/stereo, any rate 8-96 kHz, resampled to 48 kHz). Open a `.WAV` from Files, use the dock icon,
or say "play ode to joy", "pause", "volume 40" through Friday.

## Network
VirtualBox: Settings > Network > Adapter 1 > NAT, Adapter type **Intel PRO/1000 MT Desktop (82540EM)**.
DHCP runs at boot (the top bar shows the IP). Terminal commands:

    ip                      show MAC, IP, gateway, DNS
    ping 10.0.2.2           ICMP echo (also accepts a host name)
    nslookup example.com    DNS A lookup;  dns 1.1.1.1  changes the server
    wget http://host[:port]/path [FILE.TXT]   HTTP GET, prints the start, optionally saves to disk

**Browser** (dock globe icon): type a URL + Enter, click links, Backspace = back, wheel/PgUp/PgDn scroll; .HTM files open from Files. HTTPS works via a built-in TLS 1.2 client (certificates are NOT verified yet, so encrypted but not authenticated). Page loads run in a worker thread so the UI stays live (no TLS yet). Terminal `wget` still blocks while it runs.

## Running Linux programs
Static x86-64 Linux ELF binaries run directly: put them in /BIN (or use `fpkg get http://host/prog NAME`), then type the
name in the Terminal. Included samples: `hellolx`, `lslx`, `catlx`. Not supported yet: fork/exec, pipes, threads, dynamic linking.
Build your own with `gcc -static prog.c -o prog`.
