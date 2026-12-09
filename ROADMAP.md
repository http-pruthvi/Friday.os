# Friday OS roadmap (64-bit, mouse-first, Limine + UEFI, C + NASM)

Rough effort is for one person building each piece properly. A "from scratch" browser or
media player is the *last* thing on the list, because it needs almost everything above it.

## Done
- **M1** Boot (Limine/UEFI), long mode, GDT/IDT/PIC, framebuffer, PS/2 mouse, cursor
- **M3** Real kernel: see Phase 3 below
- **M2** Physical memory manager, kernel heap, back buffer, bitmap font, PS/2 keyboard,
  PIT timer, RTC clock, window manager (drag, focus, close), taskbar,
  Terminal / Paint / About apps, reboot and shutdown (QEMU + VirtualBox)

## Status update 2026-12-09 (newest first; details and "NOT verified" lists are in CHECKLIST.md)
- [x] **Friday AI + voice** (2026-12-04..09): chat app, Terminal `ai`, `/crash` and `/file`, Ctrl+J in Notepad and Code, spoken questions over COM2 (host bridge), HTTPS POST. QEMU + mock API only. See AI_VOICE.md.
- [x] **Reliability**: kernel stack guard pages + canary (boot thread too), IST stacks with guard pages for #DF / NMI / #MC, panic screen names the cause, `crash` test commands (df, pf, stack, bstack, nmistack, canary), `ps`, `peek`.
- [x] **USB**: xHCI polled HID: boot keyboard, boot mouse, USB tablet (absolute pointer, report descriptor parsed). PS/2 mouse hardened (resync, filters) + `mouse` counters. QEMU only.
- [x] **Tests**: `make test` = 45 automatic cases (QEMU/OVMF; mock AI server, voice round trip, panics, TLS suites).
- [x] **Debug helper**: Terminal `diag` (build id, mouse, USB, network, AI) and VBOX_TEST.md.
- [ ] **Open, needs the user's VirtualBox / real PC**: mouse "teleport" bug, real AI service (default host/model are guesses), real microphone, USB on real hardware. Everything marked QEMU-only above.
- [ ] **Open, kernel**: APIC/IOAPIC + SMP (needs VirtualBox tests), interactive kernel debugger, TLS 1.2 resumption + client certs, SCM_CREDENTIALS, guard page for the remaining interrupt stacks, MP3/OGG, USB storage.

## Phase 3: a real kernel  (DONE except APIC)
- [x] Per-process address spaces (own page tables, kernel half shared)
- [x] Preemptive round-robin scheduler, kernel threads, sleep, TSS
- [x] User mode (ring 3), ELF64 loader, int 0x80 syscalls (write, exit, sleep, ticks, yield, getpid)
- [x] User faults kill only the offending process; memory is freed on exit
- [x] Tasks app: run/kill programs with the mouse, live process list, console
- [ ] APIC/IOAPIC interrupts (later, needed for multi-core); IST1 stack for the double fault done 2026-11-18; ACPI MADT/HPET parsing + HPET clock done 2026-11-16

## Phase 4: storage and files  (DONE: AHCI + FAT32 + Files + Notepad)
- [x] AHCI polled DMA, GPT/MBR, FAT32 read (LFN) + write (8.3), Files and Notepad apps (save verified)
- Disk driver (AHCI/SATA, which is what VirtualBox exposes), partition table
- Filesystem: FAT32 first (read/write), then a simple native FS
- File manager app, text editor app, image viewer (BMP/PNG)

## Phase 5: desktop polish  (IN PROGRESS: NextKDE-style glass desktop done)
- [x] Inter anti-aliased fonts, alpha/rounded shapes, blur glass, shadows, offscreen window surfaces
- [x] Wallpaper + widgets (clock, system, calendar), glass top bar, magnifying dock, launcher with search, power menu, traffic-light window chrome
- [x] Depth wallpaper, notifications, Settings app, Breakout game
- [x] Friday voice bridge over COM2 (kernel side + host script with English/Hinglish/Marathi keywords)
- [x] Sound: Intel AC97 driver (48 kHz DMA ring), chiptune sequencer, 16-bit PCM WAV playback, Music app (list, seek bar, volume, visualiser)
- [x] Photos viewer (BMP 24/32-bit, Prev/Next, opens from Files)
- [x] Paint (toolbar, brush sizes, eraser, save to PAINT.BMP) and Terminal restyled
- [x] PNG + baseline JPEG decoding (Photos, Files); large JPEGs are downscaled while decoding
- [x] Browser inline images (<img> PNG/JPEG over http/https/file, up to 8 per page, click-through links)
- [x] Window resize (bottom-right grip) + maximize (green button) for Browser, Notepad, Photos
- [x] Resize + maximize for Terminal (reflows to the window, TIOCGWINSZ follows) and Files; interlaced (Adam7) PNG; type-to-search filter in Files (done 2026-11-05, QEMU-tested with disk/PICS/ADAM7.PNG). [x] Resize for Paint (already) and Music (2026-11-15), [x] progressive JPEG (2026-11-15). [x] search across subfolders (2026-11-15), [x] Terminal tabs + split view (2026-11-15), [x] HTTP keep-alive, TLS ChaCha20/AES-256, epoll, socketpair (2026-11-14/15)
- [x] USB stack (xHCI) for USB keyboard/mouse/tablet (polled; QEMU-verified only, real PCs still to test)
- Better UI toolkit: buttons, menus, text boxes, scrollbars, anti-aliased TTF fonts
- Calculator, settings, clock/calendar, screensaver

## Phase 6: networking  (DONE except TLS)
- [x] Intel e1000 driver (VirtualBox "Intel PRO/1000 MT Desktop", QEMU e1000), polled
- [x] ARP, IPv4, ICMP (ping), UDP, DHCP client, DNS A lookups
- [x] TCP client (handshake, ACK/retransmit, window), HTTP/1.0 GET, `wget` saves to disk
- [x] Browser app: http:// pages, redirects, chunked, HTML render (headings, links, lists, bold, pre), URL bar, back/reload, file: pages
- [x] TLS 1.2 client (X25519 + AES-128-GCM, SHA-256) so https:// works; tested against OpenSSL
- [x] Non-blocking page loads (network worker thread)
- [x] TLS: certificate chain + signature verification (RSA, ECDSA P-256, /CA.PEM trust store)
- [x] TLS: ECDSA P-384 (+SHA-384) for certs and key-exchange signatures (2026-11-05; QEMU-tested vs openssl s_server with P-384 chain; also P-256/P-384 mixed chains on host)
- [x] TLS 1.3 client (2026-11-05): TLS_AES_128_GCM_SHA256 + x25519, HKDF key schedule, CertificateVerify + Finished, KeyUpdate; RSA-PSS (rsa_pss_rsae_sha256/384/512) also in TLS 1.2. QEMU-tested vs openssl s_server (RSA, P-256, P-384 certs, 1.2+PSS)
- [x] TLS: ChaCha20-Poly1305 / AES-256-GCM suites (done 2026-11-15)
- [x] TLS: P-256 key share + HelloRetryRequest (2026-11-15). [x] TLS 1.3 session resumption (PSK tickets, 2026-11-17). [ ] TLS 1.2 resumption, client certs, revocation, real-internet test
- [x] HTTP: chunked encoding, redirects; async fetch so the UI never blocks
- [x] async fpkg download (done 2026-11-04: Packages app installs on a worker thread). [x] HTTP keep-alive (done 2026-11-15)
- [x] Intel HDA audio (src/hda.c, done 2026-11-05: controller reset, CORB/RIRB, generic codec path search pin->mixer->DAC, 48 kHz 16-bit stream; used when no AC97 is present; verified in QEMU intel-hda + hda-duplex with a wav capture, AC97 re-verified). [ ] MP3/OGG decoding, USB (xHCI)

## Phase 7: media (months)
- Sound card driver (AC'97 or Intel HDA, both emulated by VirtualBox)
- WAV playback, then MP3/OGG decoders
- Media player app (audio first; video needs a codec + A/V sync, e.g. MJPEG or H.264 decoder)

## Phase 8: browser (months, the hardest item)
- TLS 1.2/1.3 (needed for almost every site) + crypto primitives
- HTML parser, CSS engine, layout, text/image rendering
- JavaScript engine (modern sites need it; this alone is a multi-year project)
- Realistic goal: a text-and-images browser for simple/static pages.
  Alternative: port an existing small engine once there is a libc + POSIX-ish layer.

## Phase 7: app compatibility  (started)
- [x] Linux x86-64 syscall layer (`syscall` instruction, ~70 syscalls) running static glibc binaries from /BIN in the Terminal
- [x] stdin/stdout via the Terminal, file read/write/dir listing on FAT32, malloc/time/uname/getrandom
- [x] `fpkg get URL [NAME]` installs a static Linux program from the internet (http/https) into /BIN
- [x] fork/execve/pipes/signals/threads (futex, clone), busybox sh
- [x] real munmap (frees pages), mremap, sendfile (done 2026-11-05; tested bin/memlx: 20 x 64 MB mmap/munmap, mremap keeps data, sendfile to tty). [x] demand paging (2026-11-13), [ ] real POSIX job control (process groups, tcsetpgrp, SIGTSTP; Terminal-level Ctrl+Z/jobs/fg/bg/& done 2026-11-13, ash still says "job control turned off"), timed futex
- [x] dynamic linking (PT_INTERP + ld.so), Python 3.12, Lua, C++
- [x] AF_INET sockets (TCP via the single stack connection, UDP table), real poll/ppoll/select, /dev/null|zero|urandom, /etc/resolv.conf|hosts|hostname|passwd (done 2026-11-04; tested: Python UDP echo + http.client in QEMU; getaddrinfo DNS names, epoll, listen/accept, /proc not yet)
- [x] Linux GUI path v1 (done 2026-11-04): Friday window syscalls 500-503 (gui_open, gui_present XRGB32 buffer, gui_event key/mouse/close, gui_close) in src/gui.c; tested with bin/guilx in QEMU. SDK: sdk/friday_gui.h (header-only: window, pixels, lines, 8x16 text, events) + sdk/gdraw.c (dynamic glibc drawing app, bin/gdraw, verified in QEMU). Not yet: X11/Wayland protocol (needs AF_UNIX sockets), SDL/GTK backends, resize, shared-memory present
- Reality check: Chrome/Firefox need threads, GPU, a full libc stack and thousands of syscalls; Windows apps need a Wine-class layer. Not near-term.

- Speed pass (2026-11-03): 1-second background cache, topbar clock/RTC cached per second, frame profiler (serial) in kernel.c. Next: cache dock/topbar blur, dirty rects.
- Speed pass 2 (2026-11-04): gfx_flip writes only changed pixels (shadow copy of the screen; flip 21 ms -> ~5 ms in QEMU, 0-2% pixels on a still desktop; cursor lifted before each flip), damage rectangles in wm.c (a pure window drag redraws only the touched area plus every window overlapping it; falls back to a full redraw near the top bar/dock, on stale 1 s cache, notifications, menus, hover, key/anim/blink). Window-drag frame: ~10 ms clipped vs ~38-44 ms full (QEMU TCG). Profiler prints full vs clipped counts.
- Blur-result cache (checksum-keyed) for topbar/dock/notification glass: unchanged backdrop = memcpy, no re-blur.
- Linux phase 2 (2026-11-03): fork/vfork/clone(no threads), execve, wait4, pipe/pipe2, dup2 on pipes, kill, process table with zombies/orphans, refcounted fds. Verified: fork+pipe+exec+wait in QEMU. Pending: threads (CLONE_THREAD), signals, demand paging/munmap, dynamic linking, shebang.
- Signals (2026-11-03): rt_sigaction/sigprocmask/sigreturn, kill with handlers, SIGCHLD, pause, EINTR in blocking calls, default actions. Termios raw mode (ICANON/ECHO) + minimal ANSI in Terminal. BusyBox 1.36 static (ash, grep, sed, awk, vi...) bundled in /BIN/BUSYBOX; terminal runs applets by name; execve falls back to BusyBox applets. Pending: threads (CLONE_THREAD/futex wait), job control, dynamic linking.
- Threads (2026-11-03): clone(CLONE_THREAD), shared address space w/ ref-safe reaping, futex WAIT/WAKE/WAKE_OP/REQUEUE, set_tid_address clear-tid, exit vs exit_group semantics. Verified pthread mutex/condvar/join/TLS. Pending: dynamic linking (PT_INTERP), job control, munmap/demand paging, sendfile, timed futex (absolute).
- TLS certificate verification (2026-11-04): pki.c = SHA-384/512, Montgomery bignum, RSA PKCS#1 v1.5, ECDSA P-256, X.509 chain + validity + SAN hostname checks against /CA.PEM (Ubuntu Mozilla bundle, 122 roots); ServerKeyExchange signature verified. Terminal: tlsverify on|off. Verified in QEMU with an own RSA-4096 root + EC intermediate/leaf (accepted), unknown root (rejected). Not supported: P-384/RSA-PSS signatures, revocation, name constraints. Refresh disk/CA.PEM occasionally.
- Dynamic linking (2026-11-04): PT_INTERP loader (ld.so at 0x7E0000000000, AT_BASE), shared libs in /LIB under derived 8.3 names (lib_alias in lsys.c + tools/mklib.py; /lib, /usr/lib paths redirect), unique st_dev/st_ino, mmap (fixed/zeroed/file-backed, PROT_NONE reservations lazy, mprotect maps pages). Verified: dynamic C, libm, C++ (libstdc++/libgcc_s), pthreads, and Debian lua5.4 (+readline/tinfo) running scripts. Disk now ships glibc 2.39 libs (~6 MB). Pending: demand paging/munmap, job control, sendfile, GUI path for Linux apps.
- Python 3.12 (2026-11-04): Ubuntu python3.12 runs (stdlib as /PY/lib/python312.zip, extension .so in /PY/lib/python3.12/lib-dynload, PYTHONHOME=/PY via default env). Shared read-only file cache (12 slots / 28 MB) so repeated opens of big files are instant. LFN reading works up to 63 chars; LFN writing (long names created inside Friday) still pending.
- Long file names (2026-11-04): FAT driver now writes LFN entries (up to 63 chars, ~N short aliases, case preserved) for files and folders; verified with mtools. Pending: GUI window path for Linux apps, demand paging, job control.

## Remaining (as of 2026-11-04), roughly in order
1. ~~Linux GUI path v1 + sdk/friday_gui.h toolkit + gdraw demo~~ done; X11 server (needs AF_UNIX) and SDL backend left for later, so real GTK/Firefox stay out of reach for now
2. ~~Linux sockets + /dev, /etc stubs~~ done (epoll, listen/accept, /proc left)
3. ~~Async fpkg + Packages app + launcher icons~~ done (src/pkg.c; catalog /PKGS.TXT, installed registry /APPS.TXT, generated icons; busybox.net URL untested, TLS may fail on P-384 chains)
4. ~~Speed pass 2~~ done (diff-flip + damage rects for window drags). Typing/caret blink now redraw only the front window (2026-11-16). Left: damage rects for timer/poll updates, per-window blur cache, KVM-speed measurements on VirtualBox
5. Demand paging (munmap, mremap, sendfile, COW fork done; Terminal job control done; demand paging for anonymous memory done 2026-11-13; POSIX job control still open)
6. ~~Terminal+Files resize, Adam7 PNG, Files search~~ done; Paint resize done 2026-11-13; Music resize, progressive JPEG, subfolder search, Terminal tabs/split all done 2026-11-15
7. Hardware: Intel HDA done (QEMU-verified only); left: USB (xHCI), APIC/multi-core, real-hardware test
8. ~~TLS 1.3 / P-384 / PSS~~ done 2026-11-05 (QEMU vs openssl only)
9. Windows app compatibility (PE loader + Win32 shim, e.g. Wine-style) - research item, very large

## What a full OS needs (checklist, 2026-11-04) - status for Friday OS
Kernel: memory (demand paging, munmap, swap, copy-on-write fork: missing), scheduler (preemptive: done; priorities, idle hlt + idle measurement: done; SMP/APIC, frequency scaling: missing), interrupts (PIC: done; ACPI tables + HPET clock: done, APIC/IOAPIC interrupts/SMP: missing), security (ring 0/3 + pointer checks: done; users, permissions: missing), IPC (pipes, signals, Unix sockets: done; shared memory, semaphores: missing).
Storage: FAT32 (done, with LFN); journaling/own FS, permissions, NVMe, USB storage, block cache: missing.
Drivers: keyboard, PS/2 mouse, USB HID (xHCI, QEMU only), e1000, AC97, HDA, framebuffer (done); Wi-Fi, Bluetooth, GPU accel, touchpad, ACPI/battery: missing.
Networking: TCP/IP, DNS, DHCP, TLS client (done); IPv6, firewall, listen/accept server sockets, Wi-Fi: missing.
User space: GUI, text browser, terminal, Linux compat (done); installer, package manager UI, accounts/login, clipboard, drag and drop, accessibility: missing.
Apps: JavaScript-capable browser (biggest item), office/PDF viewer, video player, mail, calendar: missing.
Dev/reliability: serial log (done); panic screen + crash dump/backtrace (done), kernel debugger (interactive: missing), automatic tests (done, 45 cases; no CI server), BIOS boot, secure boot: missing.
Goal-based order: real PC -> USB, ACPI, NVMe first; apps -> sockets, GUI path, JavaScript browser; learning/final-year project -> polish, tests, documentation.

Working mode: build the Remaining list above one item at a time, in order.
