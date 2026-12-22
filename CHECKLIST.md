# Friday OS - Master Checklist + Estimate
Last updated: 2026-11-05 (plan revised: Office suite + student apps; 2-month window)
Legend: [x] done  [~] partly done  [ ] not started  |  Test column: Q = QEMU only, V = VirtualBox verified, H = real hardware verified, - = not testable/none
Rule: after EVERY task I update (1) the item rows, (2) the Changelog at the bottom (what was done, what did NOT work, what is still unverified), (3) Known issues.

## 0. Honest estimate: "how far from Windows?"
Size reality: Windows is tens of millions of lines of code, built over 30+ years by thousands of engineers, plus an ecosystem (drivers from every vendor, millions of apps).
Friday OS today: ~17,000 lines of C in the kernel + apps, built mostly in the last ~4 days of 64-bit work, tested only in QEMU.

My pace: about 2-4 roadmap items per day when you reply "Next". That pace holds for things I can write AND test in QEMU (protocols, file formats, syscalls, UI).
It does NOT hold for: real hardware drivers (needs your PC tests), GPU acceleration, big ports (browser engine), anything that needs hardware I cannot emulate.
So the true bottleneck is testing on real machines/VirtualBox, not typing code.

| Level | What it means | Rough time at current pace | Confidence |
|---|---|---|---|
| A. Daily-usable simple PC | Boots on a real PC, USB kb/mouse, NVMe/SATA, ethernet, files/notes/terminal/media, stable, no crashes in a day of use | 1-2 months (30-60 days) | medium (depends on real-HW testing by you) |
| B. Useful power-user OS | Linux CLI tools + dev tools, Python, SDL/X11-style GUI apps, simple JS browser (port a small engine), installer, multi-user, clipboard/drag-drop, Wi-Fi for 1-2 chipsets | 4-8 months | low-medium |
| C. Modern-app OS | Chrome/Firefox, VS Code (Electron), games with GPU: needs GPU driver or software GL, full threading/epoll/AF_UNIX/X11 or Wayland, sandboxing | 1.5-3 years | low |
| D. "As good as Windows" | Win32 app compatibility (Wine-class), vendor driver breadth, security model, updates, accessibility, huge app ecosystem | 10+ years for a team; not reachable solo at any pace. Wine alone took ~30 years | high that it is NOT reachable |
Realistic target: level A in ~2 months, level B in under a year. "Feels like Apple/Windows for a narrow set of tasks" is achievable; "runs everything Windows runs" is not.
Biggest multipliers: (1) you testing friday.vdi in VirtualBox every few steps (never verified so far!), (2) picking ONE goal (browser OR Linux GUI apps OR Windows apps) instead of all three.

## 1. Boot / kernel
| Item | Status | Test | Notes |
|---|---|---|---|
| Limine + UEFI/GPT boot, long mode, higher-half | [x] | Q | VirtualBox boot never confirmed by me |
| GDT/IDT/PIC, PIT, RTC | [x] | Q | |
| Physical + virtual memory, kernel heap (48 MiB) | [x] | Q | |
| Preemptive scheduler, threads, sleep | [x] | Q | single core only |
| User mode (ring 3), ELF64 loader, syscalls | [x] | Q | |
| Per-process address spaces, fault isolation | [x] | Q | |
| Demand paging / lazy allocation | [~] | Q | anonymous mmap, brk heap and stack are demand-paged (zero page on first touch, 16-page fault-around). ELF segments, file-backed mmap, mprotect and mmap MAP_FIXED are still eager |
| Copy-on-write fork | [x] | Q | fork shares pages read-only, copy on first write (vmm.c, page-fault stub in cpu.asm) |
| Swap | [ ] | - | |
| APIC / IOAPIC / HPET | [~] | Q | ACPI MADT + HPET tables parsed (`acpi` command), HPET gives clock_gettime nanosecond resolution, local APIC id/version/timer frequency probed (masked timer, no interrupts) 2026-11-16; interrupts still on 8259 PIC + PIT, no LAPIC/IOAPIC interrupt delivery, no SMP |
| SMP (multi-core) | [ ] | - | one CPU used |
| Process priorities, power saving | [~] | Q | Priorities done (Low/Normal/High, weighted scheduler, Tasks click, setpriority). Power saving: the GUI loop already slept in hlt when idle; now measured (`idle` command, ~90 % idle in QEMU with nothing running, test) 2026-11-16. CPU frequency scaling, deeper C-states, tickless idle still open |
| Panic screen / crash dumps / kernel debugger | [~] | Q | full-screen panic (exception name, RIP, regs, stack, R = restart) done 2026-11-13; crash report with backtrace + function names (KSYMS.TXT), S saves /CRASH.TXT, Terminal `crashlog`/`ksym` done 2026-11-15; D key = small post-mortem debugger (`regs`, `bt` with names, `m ADDR [N]` page-table checked, `log`, `save`, `reboot`), mirrored to serial, QEMU-tested 2026-12-13. Harness also checks `bt` function names, `log` output and `save` (CRASH.TXT). NOT verified: VirtualBox, USB-only keyboards (panic screen polls raw PS/2). No live stepping/breakpoints |
| BIOS (legacy) boot | [ ] | - | UEFI only |

## 2. Storage / filesystem
| FAT32 read/write + long file names | [x] | Q | |
| AHCI (SATA) polled DMA | [x] | Q | |
| GPT/MBR | [x] | Q | |
| Block cache | [x] | Q | 4 MiB write-through sector cache in disk.c (all backends), `cache` Terminal cmd shows hits/misses |
| NVMe | [~] | Q | polled driver, 512-byte sectors only, namespace 1; boots + reads/writes in QEMU. NOT tried on a real SSD |
| USB mass storage | [~] | Q | xHCI bulk-only SCSI driver exists, see changelog 2026-11-10; NOT tried on real HW |
| Own FS (journaling, permissions) | [ ] | - | |
| Mount/unmount, multiple disks | [~] | Q | read-only look at a second disk from the Terminal (dls/dcat/dcp, switches the one global volume temporarily, refused while programs run) 2026-11-15; real simultaneous mounts / writing / unmount still missing |

## 3. Hardware drivers
| PS/2 keyboard + mouse | [x] | Q | |
| e1000 Ethernet | [x] | Q | VirtualBox "Intel PRO/1000 MT Desktop" |
| AC97 audio | [x] | Q (wav capture) | |
| Intel HDA audio | [~] | Q | real Realtek codecs untested |
| Framebuffer (diff flip) | [x] | Q | no GPU acceleration |
| USB xHCI (USB keyboard/mouse) | [~] | Q | root-port HID boot keyboard + mouse work in QEMU (no PS/2). USB tablet (absolute pointer) via HID report descriptor since 2026-11-20 (QEMU only). No hubs, no hot-plug. NOT tried on real HW/VirtualBox |
| ACPI (battery, power, sleep) | [~] | Q | S5 shutdown (FADT + DSDT _S5), SCI enable via SMI, ACPI reset register reboot done. Battery, sleep (S3), lid/power button NOT done (need an AML interpreter / EC driver) |
| Wi-Fi, Bluetooth | [ ] | - | |
| Touchpad, touchscreen | [ ] | - | |
| GPU acceleration | [ ] | - | very large |
| Printer / webcam / mic | [ ] | - | |

## 4. Networking
| ARP, IPv4, ICMP, UDP, DHCP, DNS | [x] | Q | sandbox DNS to real internet not tested |
| TCP client | [x] | Q | one global connection at a time |
| HTTP/1.x GET, redirects, chunked | [x] | Q | keep-alive missing |
| TLS 1.2 (ECDHE x25519, AES-128-GCM) | [x] | Q | |
| TLS cert verification (RSA, ECDSA P-256/P-384, /CA.PEM 122 roots) | [x] | Q | |
| TLS 1.3 (AES-128-GCM, x25519), RSA-PSS | [x] | Q | vs openssl only; real sites untested |
| TLS ChaCha20 / AES-256 | [x] | 2026-11-15 | TLS 1.3 + 1.2, SHA-384 suites; tested vs host openssl (QEMU) |
| TLS HelloRetryRequest / resumption / revocation | [~] | Q | HelloRetryRequest + P-256 key share (TLS 1.3) and P-256 ECDHE (TLS 1.2) done 2026-11-15; resumption, revocation, client certs missing |
| Listen/accept (server sockets) | [x] | Q | TCP listen/accept (4 listeners, backlog 8, 7 connections), Python http.server and a C server tested from the host through QEMU port forwarding |
| IPv6, firewall | [ ] | - | |
| Multiple simultaneous TCP connections | [~] | Q | 3 Linux sockets at once + 1 kernel stream (wget/TLS/browser). Kernel API still one stream |
| USB mass storage (boot stick access) | [ ] | - | NEEDED for real PC: booting from a USB stick, the OS cannot read its own files from the stick without it (or a RAM disk) |

## 5. Desktop / GUI
| Glass UI, dock, launcher, top bar, widgets, notifications | [x] | Q | |
| Window manager (drag, focus, z-order, damage rects) | [x] | Q | |
| Resize/maximize: Browser, Notepad, Photos, Terminal, Files | [x] | Q | Paint, Music missing |
| Settings app | [~] | Q | few real settings |
| Clipboard, drag-and-drop | [ ] | - | |
| Multi-user, login screen, lock screen | [~] Q | 2026-11-11 | lock screen + optional startup password done (QEMU only); multi-user NOT done |
| Installer | [ ] | - | |
| Accessibility, multi-monitor, HiDPI | [ ] | - | |
| Original theme-matching icon set | [~] | Q | generated icons for installed apps; hand-drawn set missing |
| TTF fonts | [~] | Q | Inter bitmap-AA only |

## 6. Built-in apps
| Terminal, Files (search), Notepad, Paint, Photos (BMP/PNG/Adam7/JPEG baseline), Music, Calculator, Tasks, About, Breakout, Packages store | [x] | Q | |
| Progressive JPEG | [ ] | - | |
| Browser: HTML/CSS basic, images | [~] | Q | no JavaScript, limited CSS |
| JavaScript engine / modern web | [ ] | - | biggest item |
| PDF viewer, office suite | [ ] | - | |
| Video player (codec) | [ ] | - | |
| Mail, calendar apps | [ ] | - | |

## 7. App compatibility
| Linux x86-64 syscalls (~100), static + dynamic ELF, glibc | [x] | Q | |
| fork/exec/pipes/signals/threads/futex | [x] | Q | |
| BusyBox shell, Python 3.12, Lua, C++ programs | [x] | Q | |
| Sockets (TCP/UDP), poll/select, /dev, /etc stubs | [x] | Q | |
| munmap/mremap/sendfile | [x] | Q | |
| Linux GUI path (syscalls 500-503 + SDK) | [x] | Q | custom, not X11 |
| Package store (Packages app) | [x] | Q | real package downloads over internet untested |
| Real job control (setpgid, tcsetpgrp, SIGTSTP) | [~] | Q | Terminal-level job control done (Ctrl+Z, jobs, fg, bg, `&`, kill %N). Not POSIX process groups: ash inside still says "job control turned off" |
| epoll, timed futex, listen/accept, AF_UNIX, /proc | [~] | Q | listen/accept done, /proc (meminfo, uptime, cpuinfo, version, loadavg, self/status, self/cmdline, sys/kernel/*) + sysinfo done. epoll done (create/ctl/wait, level-triggered + EPOLLET/EPOLLONESHOT since 2026-11-17, 32 fds per epoll; tests eplx, epetx); timed futex (relative + absolute) done. socketpair(AF_UNIX) done (stream semantics; Python asyncio runs). Named AF_UNIX sockets done 2026-11-16 (bind/listen/accept/connect by path and abstract name, epoll, nonblocking; tests unplx + Python asyncio start_unix_server). Datagram/seqpacket boundaries, SCM_RIGHTS and socket paths as real files (stat = socket, unlink) done 2026-11-17. Named SOCK_DGRAM sockets done 2026-11-17. Still missing: SCM_CREDENTIALS, autobind, chmod/permissions |
| X11 / Wayland / SDL backend | [ ] | - | needed for GTK/Qt apps |
| Chrome / Firefox | [ ] | - | level C |
| Windows apps (PE loader + Win32 shim) | [ ] | - | level D, research only |

## 8. Quality / process
| Automated tests / CI | [~] | Q | `make test` boots QEMU and runs 8 checks (kernel self-test + Linux programs); no CI server yet |
| Real VirtualBox verification of friday.vdi | [ ] | - | ASK USER: please test every release |
| Real hardware verification | [ ] | - | |
| Documentation | [~] | - | ROADMAP.md, this file |

## 9. REVISED PLAN (2026-11-05): 2-month window, goal = "power-user OS" with own Office suite (non-negotiable) + student apps
Decision log: user chose B-lite + Word/PowerPoint/Excel equivalents as NON-NEGOTIABLE. Dropped/postponed to make room: SDL2 backend, QuickJS/JavaScript, epoll/AF_UNIX/COW fork, NVMe, multi-user login. USB xHCI only if user wants real-PC use (OPEN QUESTION).
Honest limits: not full Microsoft Office; core features + basic .docx/.xlsx/.pptx import/export. Complex files (SmartArt, macros, tracked changes, complex tables) will not open fully at first.

Update (2026-11-05 evening): user keeps specs ambitious and will code too from 2026-11-06 (two people), goal includes a real browser-level result. So JavaScript (QuickJS) + more browser (CSS, forms, keep-alive) are RESTORED as stretch items, owned by whoever is free after the Office toolkit. Collaboration: git repo + DEV.md (bundle workflow, module ownership). Fresh clone verified to build with `make image`.

### 9a. Weekly schedule
| Week | Work | Status |
|---|---|---|
| 1 | Shared UI toolkit (text box, menus, scrollbars, dialogs, tabs), rich-text engine, clipboard, undo/redo, zip (inflate/deflate) + XML reader | [~] zip+XML+clipboard store done 2026-11-05; widgets, rich text, undo, Ctrl+C/V pending |
| 2-3 | Writer (Word-like) + .docx read/write + PDF export | [ ] |
| 4-5 | Sheets (Excel-like) + formulas + charts + .xlsx/CSV | [ ] |
| 6-7 | Slides (PowerPoint-like) + present mode + .pptx | [ ] |
| 8 | Student apps (Tier 1), bug fixes, tests, docs, demo build, VirtualBox pass | [ ] |
(Student apps may be slotted between weeks if a day is free; user tests friday.vdi every week.)

### 9b. Office suite feature checklist
Writer: [ ] fonts/size/colour [ ] bold/italic/underline [ ] alignment [ ] headings/styles [ ] bullet+numbered lists [ ] simple tables [ ] images [ ] page layout [ ] undo/redo [ ] find/replace [ ] copy/paste [ ] .docx open/save (basic) [ ] PDF export
Sheets: [ ] grid + cell formatting [ ] formulas SUM/AVERAGE/IF/VLOOKUP/COUNT/MIN/MAX [ ] cell refs + fill-down [ ] sort/filter [ ] basic charts [ ] .xlsx open/save [ ] CSV
Slides: [ ] slide list [ ] text boxes/shapes/images [ ] themes [ ] present mode [ ] simple transitions [ ] .pptx open/save (basic)
Shared foundation: [x] single-line text field [x] buttons [x] menu bar + drop-downs [x] vertical scrollbar [x] horizontal scrollbar (2026-11-16) [ ] dialogs/file picker [x] tabs (2026-11-17) [x] dropdown/combo (2026-11-17) [x] checkbox (2026-11-16) [x] radio (2026-11-17) [ ] rich-text engine [x] clipboard (Notepad Ctrl+C/X/V works; other apps not wired) [x] undo stack (in text engine) [x] zip reader/writer (stored entries only on write) [x] XML DOM parser [x] raw inflate split out (inflate.c)

### 9c. Student apps (user said: add ALL; tiered so the most useful come first)
Tier 1 (do first, 1-3 days each):
[ ] Code editor (syntax highlight, line numbers, tabs, find/replace) + Run button (Python/C via tcc)
[ ] Scientific + programmer calculator (hex/bin/oct) + unit converter
[ ] PDF viewer (text + images)
[ ] Terminal tabs/split
[ ] Markdown notes with preview
[ ] Process/memory monitor (Tasks v2)
Tier 2:
[ ] Logic gate / circuit simulator, truth table + K-map solver
[ ] Algorithm visualizer (sorting, graphs, trees)
[ ] Hex viewer / objdump viewer
[ ] Todo / timetable / calendar app, Pomodoro timer
[ ] Flashcards / quiz app
[ ] Plot/graph tool
[ ] Screenshot tool, clipboard manager, zip archiver
Tier 3:
[ ] SQLite viewer (static sqlite3 + GUI)
[ ] Network tools (traceroute, port scan, packet viewer)
[ ] Paint v2 (layers, crop, filters)
[ ] Games: Snake, Tetris, Minesweeper, 2048, Chess
[ ] Widgets: weather, world clock, sticky notes
[ ] git + make + tcc as installable packages (needs syscall coverage; may fail)
Stretch (two people): [ ] QuickJS + DOM subset in Browser [ ] CSS (colours, box model, fonts) [ ] forms + cookies [ ] HTTP keep-alive [ ] tabs + bookmarks + history
Not planned: modern Chrome-class engine (Gmail/YouTube level), VS Code, Photoshop, Android Studio, Windows apps, video player (codec).
Risk: ALL tiers will NOT fit in 8 weeks together with the Office suite. Order of cuts if time runs out: Tier 3 -> Tier 2 -> Tier 1 tail. Office suite is protected.

### 9d. Previously planned, now postponed
USB xHCI (conditional), APIC/SMP, NVMe + block cache, epoll/listen/accept/AF_UNIX, real job control, demand paging + COW, multi-connection TCP, TLS leftovers (ChaCha20, AES-256, HRR), SDL2 backend, QuickJS, multi-user login, installer.

## Changelog (newest first) - what was done / what did NOT work / still unverified

### 2026-12-22 - `mouse trace`: raw pointer events for the VirtualBox jump / teleport
- Context: Pruthvi tested VirtualBox (2026-12-20): everything works except the mouse - lag, jumps, and the pointer teleports to the left side when he moves to close windows. Cause still UNKNOWN (no data yet).
- Done: the mouse driver keeps the last 64 pointer events (PS/2 packet bytes + dx/dy, USB tablet raw X/Y + the screen position they were scaled to, USB relative deltas, each with a time offset in ms). Terminal `mouse trace` prints the last 24, `mouse clear` empties the ring; plain `mouse` is unchanged.
- Verified (QEMU): harness case (3 monitor mouse moves show up as 3 PS/2 lines with dx/dy and the new position); make test see below.
- NOT verified: VirtualBox (that is the point); the tablet line in a real run (code path is the same as the QEMU tablet test, but the trace line was not exercised there).
- Next step needs from Pruthvi: in VirtualBox move to a window's close button until the pointer teleports, then run `mouse trace` and send the whole output + VM Settings > System > Pointing Device (PS/2 or USB Tablet).
### 2026-12-20 - Ask Friday AI in Slides (Ctrl+J): bullets from the slide title
- Done: Slides: Ctrl+J / Edit > Ask Friday AI: bullets sends the current slide's title and fills the slide text with 3-5 short bullet lines from the answer (bullet marks and \"1.\" numbering removed, max 6 lines of 70 chars; replaces the old text; a title-only slide switches to title + bullets; undo step). Needs an API key. Notepad, Writer, Code, Sheets and Slides now all have Ctrl+J.
- Verified (QEMU): harness case (prompt contains the slide-bullet instruction + the title); screenshot - title \"Solar power\" with the mock answer \"- Cheap / 2. Clean / * Free energy 5G\" became three clean bullets (\"5G\" kept), status \"AI bullets inserted\".
- NOT verified: a real AI service; Ctrl+Z on the bullets (normal undo_push, not exercised); present mode with the AI text; VirtualBox.
### 2026-12-19 - Ask Friday AI in Sheets (Ctrl+J)
- Done: Sheets: Ctrl+J / Edit > Ask Friday AI sends the text of the active cell (a question) and writes a one-line answer into the cell BELOW (undo step; the cell below is overwritten; an answer starting with = + - @ gets a leading ' so it never becomes a formula). Only the first line of the answer is used (cap 200 chars). Needs an API key (offline helper refuses editing requests).
- Verified (QEMU): harness case (prompt contains the spreadsheet instruction + the typed text); screenshot - "capital of france" in A1, mock answer "Paris" in A2, status "AI answer in the cell below".
- NOT verified: a real AI service; Ctrl+Z on the answer (code path is the normal undo_push, not exercised); Slides has no Ask AI; VirtualBox.
### 2026-12-17 - Friday AI offline helper (built-in, no key, no network)
- Done: src/ai_local.c. With no API key in /AI.CFG, Friday AI (chat window, Terminal `ai`, voice) answers from a built-in helper instead of asking for a key: ~25 hand-written answers about Friday OS (commands, apps, shortcuts, crash screen/debugger, network, VirtualBox hints, voice, Office apps), integer math (`12 * 7 + 3`, + - * / % and brackets), opening apps ("open paint", "kholo paint" -> ACTION line), live uptime and IP. Answers start with "[offline]". Unknown questions get an honest "I only know Friday OS" line; text-editing requests (Ctrl+J) are refused with a pointer to /key. Setting a key switches to the online model as before.
- This is NOT a language model: keyword matching over a fixed table (a question needs 2 matching words). It cannot chat, summarise or write.
- Verified (QEMU): harness case (AI.CFG removed in a fresh VM: commands, math = 87, opening paint, crash question, unknown question); screenshots of the chat window (debugger answer, "kholo paint" opened Paint).
- Hinglish: keywords kholo/khol/chalu, madad, band, tala, greetings (hi/hello/namaste), thanks; 5 Hinglish questions are in the harness case. NOT verified: other Hinglish wording, wrong matches on unusual wording (a greeting word as the start of a short question, e.g. "history", also counts as a greeting), VirtualBox.
- Not started: the "tiny neural model" (llama2.c-style, TinyStories ~15M) as a Linux program: needs a model file from the internet (my sandbox download attempt was blocked) and gives only short children's stories, no Q&A.
### 2026-12-17 - Ask Friday AI in Writer (Ctrl+J) + tests for Code / Writer Ctrl+J
- Done: Writer: Ctrl+J / Edit > Ask Friday AI sends the selected text (or the whole document, first 2.5 KB) to Friday AI; the answer (``` lines removed) replaces the selection or is appended after a blank line, as its own undo step (Ctrl+Z restores the old text). Formatting of the replaced text is lost (plain answer takes the current style). New harness cases: Code Ctrl+J (request prompt) and Writer Ctrl+J (request prompt).
- Verified (QEMU): screenshots - answer with 2 paragraphs replaced the selected sentence, Ctrl+Z brought it back (bug found on the way: the answer merged into the previous typing undo step when it came back within 1.2 s, so Ctrl+Z emptied the page; fixed). Harness cases pass.
- NOT verified: a real AI service; Sheets/Slides (no Ask AI there); answers over 5 KB; non-ASCII; VirtualBox.
### 2026-12-09 - `diag` command, build id, VirtualBox test checklist
- Done: Terminal `diag` prints build id (git commit, "-dirty" if tracked files changed; generated into build/buildid.c on every make), screen size, uptime, mouse/USB counters, network state and the AI config status (key set or not, never the key) in one screen, to paste when reporting problems from VirtualBox/real PCs. New VBOX_TEST.md: 10-minute step list for the three things still unverified outside QEMU (mouse, real AI service, voice).
- Verified (QEMU): harness case for `diag` (build line, PS/2 counters, net up, AI status); make test 45/45; the build id changes with the commit.
- NOT verified: VirtualBox itself (that is what the checklist is for); the build id when building from a source ZIP without git (it says "unknown").
### 2026-12-09 - Ask Friday AI in the Code editor + voice bridge bug fix
- Done: Ctrl+J / Edit > Ask Friday AI now also works in Code (instruction/comment -> code, code -> fix/improve; ``` fences the model adds are removed). Notepad and Code share one helper (ai.c `ai_edit_ask/poll`). Bug fixed in tools/friday_bridge.py: "ode|joy" matched inside "code"/"mode", so "open code" played Ode to Joy; now whole-word. New harness case for phrase routing (11 phrases: commands vs questions).
- Verified (QEMU): screenshot - a "// function that adds two numbers in C" comment sent from Code was replaced by the mock's fenced answer without the fences (43 chars, status "AI answer inserted"); the bridge routing case; make test 44/44.
- NOT verified: a real AI service; Writer/Sheets/Slides (no Ask AI there); the Code path now has a harness case for the request prompt (2026-12-17); fence stripping is still screenshot-only.
### 2026-12-06 - Notepad "Ask Friday AI" (Ctrl+J)
- Done: in Notepad, Ctrl+J (or Edit > Ask Friday AI) sends the selected text (or the whole note, first 2.5 KB) to Friday AI with an instruction to answer/improve it; the answer replaces the selection (or is added at the end of the note) and Ctrl+Z undoes it. Runs on the same background job as the chat window (ai.c `ai_async_start/poll`, owner-tagged), so the desktop never freezes. If the AI fails, a notification shows the error.
- Verified (QEMU): screenshot - a selected instruction was replaced by the mock answer, status bar "AI answer inserted"; harness case checks the mock API receives the editor instruction + the text; make test 43/43.
- NOT verified: a real AI service, very long notes (only 2.5 KB is sent), only one AI request at a time (a second one says "busy"), non-ASCII text (sent as '?'), Writer/Code/other apps (only Notepad has it).
### 2026-12-06 - Friday AI: robust against thinking models (max_tokens 2000, /extra)
- Done: max_tokens 700 -> 2000 (a "thinking" model such as Gemini 2.5 spends tokens on reasoning first, so a small limit could give an empty answer); `extra=` line in AI.CFG / `/extra "field":"value"` adds raw JSON members to every request (for Gemini e.g. `"reasoning_effort":"none"`; other services may reject unknown fields, so it is off by default); an empty answer with finish_reason "length" now says so and names the fix. `/extra off` removes it.
- Verified (QEMU): the mock API receives max_tokens 2000 and the extra field; make test 42/42.
- NOT verified: that Gemini accepts "reasoning_effort":"none" (docs page could not be fetched here - robots block), the default host/path/model names against the real service, any other provider.
### 2026-12-06 - Guard pages under the #DF / NMI / #MC (IST) stacks
- Done: after the page allocator is up (`idt_guard_stacks`), the three IST stacks move from static arrays to page-allocator memory with an unmapped guard page below each (#DF 16 KiB, NMI 8 KiB, #MC 8 KiB). A handler that runs past its stack now faults and the panic screen says "Kernel stack overflow in the NMI handler stack" (or double fault / machine check) instead of silently overwriting memory below. If an allocation fails the old static stack stays in use. New test command `crash nmistack` (the NMI handler recurses on purpose; software `int 2`).
- Verified (QEMU): harness panic case now includes `crash nmistack` -> the named panic; `crash df` and the NMI panic still work with the moved stacks; make test 42/42.
- NOT verified: overflow of the #DF stack and the #MC stack (only NMI is exercised; a #DF stack overflow has no fallback stack left and ends in a triple fault/reset by design), a real NMI or #MC on hardware, VirtualBox.
### 2026-12-06 - Friday AI reads files: /crash and /file
- Done: in the Friday AI window `/crash` sends the saved panic report (CRASH.TXT, press S on the panic screen) and asks for the likely cause and what to check; `/file NAME [question]` sends a root-folder file (first 2.8 KB, non-ASCII replaced by '?') with the question. The window only shows "/crash" or "/file NAME ...", not the whole file. (Ctrl+V paste added the same day.)
- Verified (QEMU): harness case "Friday AI /crash and /file" types both commands into the real window (opened through the voice bridge) and the mock API receives the file text + the instruction; make test 42/42.
- NOT verified: how good the AI's explanation is (needs a real key; sandbox has no route to a real service), files in sub-folders, files over 2.8 KB are cut, VirtualBox.
### 2026-12-04 - Voice controlled: spoken questions go to Friday AI, answers are spoken back
- Done: the existing voice bridge (host mic -> COM2) now has CMD 12 "ask" (text up to 250 chars). tools/friday_bridge.py: a short command ("open files", "hey Friday open the browser", "close", "volume 40") still acts as before (now also writer/sheets/slides/code/ai); anything else is sent as a question. The kernel opens/uses the Friday AI window, shows "You: (voice) ...", and sends the answer back on COM2 as 0x02 text 0x03; the bridge reads it aloud with pyttsx3 (or prints "Friday: ..."). New bridge reader thread separates ack bytes (0x06) from speech.
- Verified (QEMU): harness case "voice bridge over COM2" (QEMU 2nd serial = unix socket): the real bridge script sends an app command (both acks seen, guest logs ok), then a question; the mock API answer arrives back at the host as speech text; make test 41/41.
- NOT verified: the microphone and speech recognition (SpeechRecognition uses Google online, needs pip install SpeechRecognition pyaudio pyttsx3 on the host PC), pyttsx3 speaking, the VirtualBox COM2 host pipe on Windows (the Windows branch uses PeekNamedPipe so reading does not block writing; written without a Windows machine to test), Hinglish/Marathi questions (only ASCII reaches the OS; Devanagari becomes '?'), and a real AI service.
### 2026-12-04 - Friday AI: a chat assistant inside the OS (app + Terminal `ai`)
- Done: new src/ai.c. HTTPS POST (net.c `http_post_json`; POST never reuses a kept-alive connection) to any OpenAI-compatible chat API. Settings in /AI.CFG (host, path, model, key, port, tls; default = Gemini's OpenAI-compatible endpoint, model gemini-2.5-flash). The key is typed once with `/key ...` in the app and saved to AI.CFG on the disk (plain text; never in the image or repo). Friday AI window (dock + launcher, worker thread so the desktop never freezes, scrolling, word wrap, last 8 messages sent as context, /key /model /config /clear). Terminal: `ai <question>`, `open ai`. The assistant can open apps: an answer ending in "ACTION: open <app>" launches that app (opening only, never commands). Reply text is turned into ASCII (curly quotes, dashes, bullets).
- Verified (QEMU): new harness case "Friday AI over HTTPS" against a host mock API with certificate checking ON (private CA): path, Authorization header, JSON body, history grows (msgs=2 then 4), escapes/unicode decoded; screenshot of the chat window with a mock answer + ACTION opening Paint; make test 40/40.
- NOT verified: a REAL AI service (the sandbox has no route to Google/OpenAI, so the default host, model name and the real TLS handshake to it are untested - this is also the open "real-internet test" of the TLS item); VirtualBox/real PC; very long answers (reply buffer 5 KB, response 20 KB: a longer JSON body is cut and shows an error); non-English text beyond ASCII; non-ASCII typing (only 32..126). Paste (Ctrl+V, first line of the clipboard) was added 2026-12-06 and checked by screenshot in QEMU (copied in Notepad, pasted after `/key `), not by a harness case.
### 2026-12-01 - NMI and machine check get their own IST stacks; NMI in user mode panics
- Done: the TSS now has IST2 (NMI, 8 KiB) and IST3 (machine check, 8 KiB) besides IST1 (double fault), so these two can be reported even when the current kernel stack is unusable. Also fixed: an NMI or machine check that hit while a user program was running used to just kill that program as if it had faulted (the exception handler treats ring 3 as "the program's fault"); they are hardware reports, so now they always give the panic screen.
- Verified (QEMU): the monitor command `nmi` gives "KERNEL PANIC: Non-maskable interrupt (vector 2)" on the serial port; new harness check in the panic case (fresh VM); make test 39/39 (warning-free build).
- NOT verified: the machine-check IST path (QEMU's default CPU cannot inject one in this harness), NMI while a user program runs (code path is the changed `if`, no test), VirtualBox/real PC, saving CRASH.TXT after an NMI. The NMI handler is still "panic", not "log and continue" (a real PC sometimes raises harmless NMIs, e.g. a watchdog or a chipset error report).
### 2026-11-30 - Boot thread gets its own guarded stack (guard page + canary); `crash bstack`
- Done: thread 0 ("kernel": the Terminal and the whole GUI run on it) used to run on the small stack Limine gave us, with no guard page and no canary. `sched_boot_stack()` (sched.c) now allocates a 128 KiB stack + 1 guard page right after `sched_init()`, puts the canary on it, switches `rsp` to it (rbp = 0 ends the backtrace) and continues the boot in `kmain_rest()`; it runs before interrupts are on. `sched_guard_hit` now also covers thread 0, so an overflow of the GUI thread gives "Kernel stack overflow in thread 0 (kernel)" with "[guard page hit]" like every other thread. New Terminal command `crash bstack` recurses on the boot thread until the stack is used up (300 frames of ~500 bytes).
- Verified (QEMU): normal boot to the desktop and all Terminal-driven test cases still work on the new stack; harness case "panic screen: crash df / pf / stack" now also runs `crash bstack` (fresh VM, expects "[guard page hit]"); make test 39/39 (build warning-free).
- NOT verified: VirtualBox/real PC; actual stack use of the GUI thread was not measured, so 128 KiB (old Limine default was 64 KiB) is a safe-side guess, not a measured need; interrupt stacks / IST stacks (NMI, machine check) still have no guard page; a local array bigger than the 4 KiB guard (e.g. `char buf[20000]`) can jump over the guard page, the same limit as for every other thread.
### 2026-11-20 - USB tablet (absolute pointer) + report-protocol mouse in the xHCI driver
- Done: for a HID interface that is not a boot keyboard/mouse (class 3, subclass 0) the driver now reads the HID report descriptor (small parser: X, Y, wheel, 3 buttons, absolute or relative, report id) and, if it describes a pointer, polls the interrupt endpoint and feeds it to the same mouse queue (`mouse_abs()` for tablets: value scaled to the screen; relative values go through `mouse_move`). Before, a USB Tablet (the VirtualBox default when "USB Tablet" is chosen) either gave garbage deltas or no motion. `usb` / bootlog show "tablet" and the parsed report layout. Boot keyboard/mouse path unchanged; other class-3 interfaces (media keys etc.) are read but ignored if they are not pointers.
- Verified (QEMU, `-machine q35,i8042=off -device qemu-xhci -device usb-tablet`, no PS/2): log shows "HID tablet ready" with layout abs, x 16 bit max 32767, y 16 bit, 3 buttons, wheel 8 bit; QMP absolute move (24576,16384) puts the pointer at pixel (960,400), (4096,30000) at (160,732); a click on "Start" in the setup wizard advances to the next page.
- NOT verified: VirtualBox (its tablet descriptor is parsed by the same code, but I never saw it); wheel on a tablet; multi-touch / digitizer-page tablets (Usage Page 0x0D), devices behind hubs, more than 2 endpoints per device (MAXEP 2), a tablet whose report id is non-zero (code written, untested).
### 2026-11-20 - Guard pages under kernel stacks; PS/2 mouse hardening + `mouse` command
- Guard pages: every kernel thread stack now has an unmapped page below it (block = 1 guard + 4 stack pages; `vmm_guard_page` splits the 1 GiB / 2 MiB direct-map page and clears Present, shared by all address spaces; remapped when the thread is reaped). Touching it faults at once; the exception handler (vector 14, or 8 through IST1) recognises the address (`sched_guard_hit`) and the panic screen says "Kernel stack overflow in thread N (name)" with "[guard page hit]". The canary stays as second layer (message now "Kernel stack canary overwritten in thread ..."); new `crash canary`. VERIFIED (QEMU): make test 39/39, panic case now covers df, pf, stack (guard), canary.
- NOT done here: boot thread (0) got its own guard page + canary on 2026-11-30 (see above); a stack overflow in an interrupt/IST stack is still not covered.
- Mouse (reported: pointer does not follow, jumps): not reproduced in QEMU. Hardened the PS/2 driver for the likely cause, lost bytes when interrupts are delayed (VM): half packets are dropped if the next byte comes 30 ms+ later (resync), ACK/self-test bytes are never taken as a packet start, -128 deltas (misaligned packet) filtered, bounded IRQ loop. New Terminal command `mouse` shows counters (PS/2 packets, bad first byte, timeouts, overflow drops, jumps filtered, USB reports). Verified in QEMU only: counters count and the pointer moves normally. NOT verified: that this fixes the VirtualBox problem. Not covered: USB tablet (absolute) devices are not supported by the xHCI driver (boot-protocol mice only); in VirtualBox use Pointing Device = PS/2 Mouse.
### 2026-11-18 - Kernel stack overflow detection (canary)
- Done: every kernel thread stack (16 KiB) now starts with a 32-byte magic value at its lowest address; the scheduler checks the running thread's value on every timer tick and every yield. If it was overwritten the panic screen says "Kernel stack overflow in thread N (name)". New `crash stack` spawns a kernel thread that recurses (35 frames of 496 bytes) to reproduce it.
- Verified (QEMU): `crash stack` gives the panic text on screen and serial; harness case "panic screen: crash df / pf / stack" (fresh VM per crash); make test 39/39. A first version of the test hog wrote only every 64th byte and skipped the 32-byte canary (no panic): the hog now writes every 8 bytes; a real overflow that skips over the canary (a big local array, e.g. `char buf[20000]`) is still not detected.
- NOT verified: VirtualBox/real PC; thread 0 ("kernel": the boot stack set up by the bootloader, where the Terminal and the GUI run) has no canary; there is still no guard page, so an overflow still corrupts the neighbouring memory before the next tick notices (a few hundred bytes in the test); user threads' kernel stacks are covered (same code), but no test overflows one.
### 2026-11-18 - Double fault gets its own stack (IST1); `crash df`
- Done: the TSS now has IST1 (a private 16 KiB stack) and the double fault vector (8) uses it. Before, a broken kernel stack (the CPU cannot even push the exception frame) meant the double fault handler ran on the same bad stack and the machine triple-faulted = silent reset with no message. Now the panic screen appears ("Double fault (vector 8)", registers, backtrace line). New Terminal command `crash df` (sets rsp to an unmapped address and executes ud2) reproduces it.
- Verified (QEMU): without the IST line `crash df` reset the VM (serial log just stopped, no panic text); with it the panic screen shows and "KERNEL PANIC: Double fault (vector 8)" goes to the serial port. New harness case "panic screen: crash df / crash pf" (fresh VM per crash). make test 39/39.
- NOT verified: VirtualBox/real PC; a real stack overflow (kernel stacks have no guard page, so an overflow usually corrupts the neighbouring memory silently instead of faulting: that is the next thing to look at), NMI / machine check use the normal stack (no IST yet), saving CRASH.TXT after a double fault (S key) was not tried.
### 2026-11-18 - Games redraw only their own window (damage rect for `animate` windows)
- Done: when the only animation on screen comes from windows with `animate` set (Snake, Breakout, ...), the main loop now damages only those windows (plus the shadow margin, and every window overlapping them, same rules as typing) instead of the whole screen. A full redraw is still forced at least once a second (clock, widgets) and whenever an open animation, a modal, a notification or the Friday status is active. New: `wm_only_animate()`, `wm_damage_animated()` in wm.c.
- Verified (QEMU): Snake running for 10 s: the [prof] lines show ~58 clipped redraws at ~9.7 ms per second instead of full redraws at ~42 ms each; screenshot after 10 s has no stray rectangles (clock widget, wallpaper, the terminal window behind it are intact). make test 38/38.
- NOT verified: VirtualBox/real PC (it is the same drawing path as typing, which Pruthvi has not confirmed there yet), no automatic pixel comparison of a clipped frame against a full redraw for this path, windows with transparent/blurred backgrounds that animate (none exist at the moment).
- Test-harness note: a stray QEMU left running by my manual screenshot helper shares /tmp/vars.fd and the disk image with the harness and made a whole run fail (15 cases, timeouts); kill every qemu before `make test`.
### 2026-11-18 - Terminal `ps`; ksnprintf left-justify and %s width
- Done: `ps` lists every thread (id, name, state, CPU seconds, priority, kernel/user). BUG FOUND while writing it: ksnprintf did not know the `-` flag and ignored the width of `%s`; a format like `%-15s` printed `?` without consuming its argument, so the following arguments were shifted and the kernel page-faulted (a panic from a harmless-looking format string). Now `%-Ns`, `%Ns`, `%-Nd` work (left/right justify); a selftest checks them. Unknown conversions still print `?` and do NOT consume an argument (so a wrong format string can still shift later arguments).
- Verified (QEMU): selftest 45/45, harness case for `ps`; make test 38/38 (before the ksnprintf change; after it selftest and the `ps` case only were re-run; I checked by grep that no other format in src/ uses a width on %s or a `-` flag).
- NOT verified: VirtualBox/real PC.
### 2026-11-18 - Terminal `peek` (memory dump, page-table checked)
- Done: `peek 0xADDR [bytes]` prints a hex + ASCII dump (8 bytes per line, default 64, max 256, count in decimal or 0x...); `peek` alone continues after the last dump. Before reading, `mem_va_ok()` (mem.c) walks the current page tables (4-level, 1 GiB / 2 MiB / 4 KiB pages, canonical check) through the HHDM, so an unmapped address prints "... is not mapped" instead of crashing the kernel. Works with `ksym` / `crashlog` addresses (a panic backtrace address can be dumped to look at the code).
- Verified (QEMU): 3 new harness cases (mapped kernel memory at 0xffffffff80000000 dumps and continues, 0x10 is refused); make test 37/37.
- NOT verified: VirtualBox/real PC. Limits: read-only (no poke/breakpoints/single-step yet, so this is the first step towards the interactive debugger, not the debugger itself), it checks "present" only (a mapped MMIO page is read as is), no user-space address spaces (only the current CR3), the walk is not locked against another CPU changing tables (there is only one CPU).
### 2026-11-17 - AF_UNIX named datagram sockets
- Done: socket(AF_UNIX, SOCK_DGRAM) + bind(path or abstract name) + sendto(name) + recvfrom (gets the sender's bound name; an unbound sender gives address length 0 like Linux) + connect() for a default peer (then send/write/recv/read) + sendmsg/recvmsg with msg_name + poll/epoll (IN when a datagram is queued, OUT always). Message boundaries kept (short buffer cuts the datagram), up to 8 queued datagrams of 2048 bytes per receiver (EMSGSIZE above; a full queue blocks or returns EAGAIN), queue is allocated on first use. Errors as on Linux: ENOENT (no such name/file), ECONNREFUSED (file exists but the socket is gone, or a connected peer whose receiver closed), EPROTOTYPE (target is a stream socket), ENOTCONN (no destination), EOPNOTSUPP for listen().
- Reworked: the name of a socket is released when its last descriptor is closed even if datagram peers still point at it (separate `peers` count).
- Verified (QEMU): new test `dgnx` (two named sockets, reply to the sender's name, poll, truncation, EAGAIN, unbound sender, connect+send, 4 error cases); same program on host Linux prints the same lines except the Linux-specific details I adjusted to match (ENOTCONN 107, unbound sender length 0). make test 34/34.
- NOT verified: VirtualBox/real PC. Not done: SCM_RIGHTS/credentials on datagram sockets, SO_RCVBUF/SO_SNDBUF sizes (setsockopt is accepted and ignored), MSG_PEEK/MSG_TRUNC, datagram queues of more than 8 messages, autobind (an unbound socket cannot receive replies), /dev/log is not provided.
### 2026-11-17 - UI toolkit: radio buttons, tab bar, drop-down list (+ combo keyboard: ui_combo_key, Up/Down/Enter/Space/Esc, selftest)
- Done (ui.h / ui_widgets.c): `ui_radio_draw/hit` (same size as the check box), `ui_tabs_draw/hit` (n equal tabs, accent underline on the selected one, hover pill), `ui_combo_t` + `ui_combo_draw/mouse` (closed box with chevron; open list under it; click picks, click elsewhere closes and is swallowed; draw it LAST so the open list overlaps the content). All stateless apart from the small struct the app keeps; no allocation. Terminal `uidemo` now has three tabs (Basics: check boxes + text field, Choices: radio group + combo, Scroll: both scroll bars).
- Verified (QEMU): selftest has new checks (tab hit areas, combo open/pick/close/ignore, radio hit area); screenshots of the demo: tabs switch, radio selects, combo opens, picks "Inches" and the label updates; make test 33/33 (before the keyboard addition; after it only selftest and a manual QEMU run of uidemo were done: Down opens, Down Down, Enter picks "Pixels").
- NOT verified: VirtualBox/real PC. Limits: the open combo list is clipped by its window (a list taller than the space below needs a taller window), no scrolling inside a long list. (Colours: widgets draw with the light palette on purpose; dark mode is a pixel filter over the finished window, so they look right in dark mode too.)
### 2026-11-17 - AF_UNIX socket paths are real files
- Done: bind() on a path now creates an 8-byte file on the FAT volume (content "FRIDAYSK"), so `ls`/Files/`dir` show it, stat() reports it as a socket (S_ISSOCK), unlink() removes the name. bind on an existing file -> EADDRINUSE, missing directory -> ENOENT. connect() needs the file to exist (ENOENT after unlink; ECONNREFUSED if the file is there but no socket behind it, e.g. after the server exited or after a reboot). After unlink the name can be bound again while old connections keep working. Abstract names (leading NUL) are unchanged and stay in memory only.
- Like Linux, the file stays after the server closes until someone unlinks it; Python's asyncio does that itself (it removes stale socket files, which works because stat says "socket").
- Verified (QEMU): unplx extended (stat is socket, unlink, connect after unlink = ENOENT, rebind, file gone) and AUN.PY checks S_ISSOCK; make test 33/33.
- NOT verified: VirtualBox/real PC. Limits: the registry of live sockets is still in RAM (after a reboot old files are only dead names), the file shows size 8 and is a regular FAT file (no real socket inode, no permissions), rename of a socket file is not tracked, a program that crashes leaves its file behind (programs normally unlink before bind).
### 2026-11-17 - TLS 1.3 session resumption (PSK, tickets)
- Done: the client keeps the NewSessionTicket the server sends after a TLS 1.3 handshake (one cached ticket: the last host; resumption master secret -> PSK) and offers it in the next ClientHello to the same host (psk_key_exchange_modes = psk_dhe_ke, pre_shared_key with binder, obfuscated ticket age). If the server accepts, the key schedule starts from the PSK, the certificate chain is not sent or checked again (it was verified in the first session), and the fresh x25519 key share still gives forward secrecy. A ticket is used once (the resumed session brings a new one) and expires with the server's lifetime (max 7 days). Works for SHA-256 and SHA-384 suites. If the server declines, the normal full handshake runs.
- Terminal: `tlsinfo` shows how many sessions were resumed and whether the last one was.
- Verified (QEMU): new harness case "TLS 1.3 session resumption (PSK)": host `openssl s_server` (AES-128, AES-256/SHA-384, ChaCha20), 3 connections each; the server verifies the binder, connections 2 and 3 are resumed (tlsinfo count >= 2, last = yes), all HTTP 200. Full make test 33/33.
- NOT verified: real servers on the internet (no network in my sandbox: different ticket sizes/lifetimes, servers that rotate keys), VirtualBox/real PC. Limits: one ticket only (switching between hosts forgets the older one), no 0-RTT early data (deliberately), tickets are not offered after a HelloRetryRequest session (P-256) - there the full handshake runs, TLS 1.2 session tickets/IDs are not implemented, the cache is in RAM only (lost on reboot).
### 2026-11-17 - AF_UNIX SCM_RIGHTS (passing open files)
- Done: sendmsg with an SCM_RIGHTS control message queues a copy of the open file (up to 8 in flight per direction); recvmsg gives them to the receiver as new fds together with the first byte of that message (control data is filled in the Linux cmsghdr layout). Works for socketpair and for connected named AF_UNIX sockets. A message without a data byte ignores the control data. If the receiver has no control buffer (or it is too small) the file is closed and MSG_CTRUNC is set. Files still in flight are closed when the socket pair is freed.
- Verified (QEMU): new test `scmx` (pipe end passed, original closed, passed copy keeps the pipe alive; fd passed to a forked child that reads from it; no-control receive -> MSG_CTRUNC); same program on host Linux gives the same lines. make test 32/32.
- NOT verified: VirtualBox/real PC. Not done: SCM_CREDENTIALS, receiving several cmsg headers in one call (only one block is written), MSG_CMSG_CLOEXEC, passing a socket over itself leaks, SCM_RIGHTS on datagram pairs is untested (same code path).
### 2026-11-17 - AF_UNIX datagram / seqpacket message boundaries
- Done: socketpair(AF_UNIX, SOCK_DGRAM or SOCK_SEQPACKET) now keeps message boundaries. One send = one message (queued whole or not at all, up to 32 messages / 8 KiB each, EMSGSIZE above that); one recv returns exactly one message, and if the buffer is shorter the rest of that message is dropped (as on Linux). SOCK_STREAM is unchanged.
- Verified (QEMU): new test `dgmx` (sizes 2/4/1, short buffer, EAGAIN, reply direction) for both types; the same program on host Linux prints the same lines. make test 31/31.
- NOT verified: VirtualBox/real PC. Not done: named SOCK_DGRAM sockets (bind/sendto by path), MSG_TRUNC/MSG_PEEK flags, SCM_RIGHTS, a blocking recv on an empty dgram pair returns 0 when the peer closed (Linux blocks only while the peer is open too, so this matches), readiness of zero-length datagrams (poll sees "no data").
### 2026-11-17 - epoll EPOLLET/EPOLLONESHOT, futex timeouts, nanosleep drift
- Done (epoll): EPOLLET (edge-triggered) and EPOLLONESHOT. ET reports a bit only when it was not set at the previous scan; any read/recv/accept (or write/send for EPOLLOUT) on the fd re-arms it, so data arriving after the program drained the fd is a new edge. ONESHOT disarms the entry after one report until EPOLL_CTL_MOD. ADD/MOD reset the state. The reported events never contain the ET/ONESHOT bits.
- Done (time): futex WAIT is relative, WAIT_BITSET is an absolute time (CLOCK_MONOTONIC, or CLOCK_REALTIME with FUTEX_CLOCK_REALTIME), a time in the past returns ETIMEDOUT at once. BUG FOUND and fixed: futex timeouts and nanosleep counted down 10 ms per sleep, but each sleep took ~30 ms under load, so a 200 ms futex wait lasted 600 ms. Both now use an absolute tick deadline (200 ms -> 200 ms, nanosleep 300 ms -> 297 ms). wall clock helper `wall_ms` shares `real_base` with clock_gettime.
- Verified (QEMU): new tests `epetx` (ET, ONESHOT, 3 futex variants; same program run on the host Linux gives the same answers) and `nsl`; make test 30/30.
- NOT verified: VirtualBox/real PC. Known limit: ET does not see "more data arrived while the fd was still readable and the program did not read" (Linux would report a new edge, mine does not); a partial read re-arms, so spurious extra reports are possible. Timer resolution is still 10 ms (100 Hz). Only epoll was changed, poll/select untouched.
### 2026-11-16 - Typing redraws only the window, horizontal scrollbar, checkbox
- Done (speed): a key press that leaves the window list, order, geometry and titles unchanged, and the caret blink, now redraw only the front window's area (the damage-rect path that window drags already used) instead of the whole screen. Safety nets: Esc, launcher/modal screens, notifications and anything that changes the window list still do a full redraw, and a full redraw is forced at least once a second. Profiler in QEMU: full redraw 29-57 ms, window-only redraw 5-7 ms. A pixel comparison of the clipped frame against a full redraw of the same screen differed only in about 450 px (mouse pointer / caret).
- Done (toolkit): `ui_hscroll_t` (+ draw/mouse, same rules as the vertical bar) and `ui_check_draw` / `ui_check_hit` in ui.h; Terminal command `uidemo` opens a window with both scroll bars, two check boxes and a text field (reference for apps, also usable by Pruthvi's apps). Selftest has 2 new checks (scroll jump/drag/release, check box hit area).
- Verified (QEMU): clicking a check box toggles it, typing in the field shows up immediately through the clipped redraw, horizontal bar jumps on a track click and drags (position 56/300 shown); make test 28/28.
- NOT done: window-content updates from timers/polls (`gui_pump`, animations) still redraw everything; per-window blur cache; radio buttons, tabs, combo box; no KVM/VirtualBox speed measurement; nothing of this was timed on VirtualBox or a real PC. Risk to watch for in VirtualBox: a stale rectangle left on screen after typing (tell me if you see one; the 1-second full redraw would repair it).
### 2026-11-16 - Local APIC probe, kill paths release cache refs
- Done: boot reads IA32_APIC_BASE, the local APIC id and version, and measures the LAPIC timer frequency against the HPET (timer masked, one-shot, stopped again: it cannot raise an interrupt); `acpi` shows it. Killing a process (Ctrl+C in the Terminal, kill syscall with SIGKILL/SIGSTOP-style force) now also releases its file-cache references.
- Verified (QEMU): `acpi` shows id 0, version 0x14, timer about 1.0 GHz after the /16 divider (QEMU's 1 GHz bus, plausible); Ctrl+C on `sleep 100` leaves 0 users in `fcache`; make test 28/28 (see below).
- NOT done on purpose: switching interrupts to LAPIC/IOAPIC, LAPIC timer as scheduler tick, starting other CPUs (SMP). Reason: every one of these changes how keyboard, mouse, disk and network interrupts arrive; a mistake means a black screen on VirtualBox or a real PC, and I can only test QEMU. Plan if wanted: opt-in `apic=1` in SYSTEM.CFG, PIC stays default, Pruthvi tests in VirtualBox first. NOT verified: VirtualBox (does it expose a LAPIC/HPET to the guest?), the background `kill %1` path.
### 2026-11-16 - Idle measurement + lazy ELF loading
- Done (power): time spent in `hlt` is counted; Terminal `idle` shows the idle percentage; test requires >= 85 % idle over 5 quiet seconds (QEMU shows ~90 %). The hlt itself was already there.
- Done (ELF): Linux programs (and their dynamic linker) are no longer copied into memory at exec. Every PT_LOAD segment is mapped lazily: a page gets a frame on first touch and is filled from the shared file cache (several segments sharing one page work; bss stays zero). The program file is read once into the cache, so repeated exec of the same program (shell scripts running BusyBox applets) skips the disk. fork copies the references, exec/exit release them. New Terminal command `fcache` lists the cache slots and users. If the cache cannot give a slot (all in use) the old eager copy is used. `fc_get` now evicts idle cache entries when memory is short (found because Python could not open its stdlib after other programs filled the heap).
- Verified (QEMU): make test 28/28 (Python 3.12, asyncio, Lua, BusyBox, fork/COW, threads, demand paging all run through the new loader); `fcache` shows 0 users after programs exit (no reference leak in the tested paths).
- NOT verified / not done: speed and memory gains are NOT measured (only reasoned: no copy of untouched pages, no disk read on the 2nd exec); mmap of files by ld.so/libraries is still eager; munmap/mprotect on an ELF segment is not handled specially; killing a process from the Terminal (Ctrl+C path `sched_kill`) was not checked for leaked cache references; VirtualBox.
### 2026-11-16 - AF_UNIX named sockets
- Done: socket(AF_UNIX) now gives a real unconnected socket: bind (path, relative path uses cwd, or abstract name with a leading 0 byte), listen, accept/accept4, connect (becomes the same connected pair as socketpair), getsockname, epoll/poll readiness on the listener, O_NONBLOCK, dup/fork, backlog 8, ECONNREFUSED/ENOENT/EADDRINUSE. 16 names at once.
- Verified (QEMU): C test `unplx` (errors, name, fork client, epoll, EAGAIN, EOF, abstract socket) and Python asyncio `start_unix_server` + `open_unix_connection`; make test 27/27.
- NOT done: the socket name does not exist in the filesystem (stat/unlink/chmod on it fail, `ls` does not show it), SCM_RIGHTS fd passing, datagram message boundaries, SO_PEERCRED, getpeername on the server side, more than 16 named sockets. This is the base an X11/Wayland server needs, but no X server exists yet. NOT verified: VirtualBox.

### 2026-11-16 - ACPI MADT + HPET (not APIC interrupts)
- Done: boot parses the ACPI tables for processors (MADT), local APIC address, I/O APICs, IRQ overrides and the HPET; HPET main counter is started and used by clock_gettime/gettimeofday for nanosecond resolution (monotonic and wall clock; before: 10 ms steps); Terminal command `acpi`; selftest checks the HPET against the 100 Hz tick.
- Verified (QEMU q35, 1 CPU): `acpi` shows 1 processor, LAPIC 0xfee00000, 1 I/O APIC, 5 overrides, HPET; selftest ok; Python monotonic_ns gives many distinct values.
- NOT done: interrupt delivery through LAPIC/IOAPIC (everything is still PIC + PIT), LAPIC timer, starting other CPUs (SMP), HPET interrupts, TSC calibration. NOT verified: VirtualBox, real PC, machines with a 32-bit HPET counter (wrap handling untested), CPUs with no HPET (falls back to the tick; only reasoning, not tested).
### 2026-11-15 - TLS: P-256 key exchange + HelloRetryRequest
- Done: P-256 ECDH (`p256_ecdh` in pki.c, on-curve check of the peer point). TLS 1.3: if the server answers with HelloRetryRequest (it wants P-256, not x25519) the client replaces the first ClientHello by a message_hash in the transcript, echoes the cookie, sends a second ClientHello with a P-256 key share and continues (works for the SHA-256 and SHA-384 suites). TLS 1.2: ServerKeyExchange with curve P-256 (signature input and ClientKeyExchange sized for 65-byte points). ClientHello is now built by one function (`build_ch`). A CCS record before the ServerHello is no longer treated as "server encrypts now".
- Verified (QEMU vs host openssl 3): selftest has 3 new checks (RFC 5903 public keys, shared secret on both sides, off-curve point rejected; vectors cross-checked with host crypto); new interop cases with `s_server -groups P-256`: 1.3 + AES-128, 1.3 + AES-256 (SHA-384 transcript), 1.3 + ChaCha20, 1.2 ECDHE P-256; the server log showed two ClientHello / two ServerHello (HRR really happened) and the page downloaded. make test 23/23.
- NOT done: P-384 / x448 key shares, second HelloRetryRequest, session resumption, client certs, revocation. NOT verified: real internet servers, VirtualBox. P-256 scalar multiplication is not constant time (timing side channel; fine for this project, not for a real client) and takes noticeable time under emulation.
### 2026-11-15 - Second disk, read-only (dls / dcat / dcp)
- Done: Terminal commands `dls N [/folder]`, `dcat N /file`, `dcp N /file NAME` (N from `disks`) read a FAT32 volume on another SATA/NVMe/USB disk. The FAT32 driver still has ONE global volume and no locking, so this is NOT a real mount: each command switches the volume to disk N, reads, restores the system volume (state saved/restored in fat32.c) and only then writes the copy to the system disk. Refused while any Linux program runs. Nothing is ever written to the other disk. src/multidisk.c.
- Verified (QEMU, 2nd AHCI disk, bare FAT32): list root and subfolder, cat, 100 KB copy identical on the host, system disk still readable afterwards, refusal while `sleep &` runs, bad disk number; make test 23/23 (5 new cases).
- NOT done: real simultaneous mounts (needs a per-volume fs handle, locking, drive letters / mount points in Files and Linux paths), writing to the other disk, safely removing a USB stick, partitions beyond the first FAT32 found, exFAT/NTFS/ext4. NOT verified: VirtualBox, real USB sticks, a disk that is being used by the Files app in the same moment (Files runs in the same thread, so it cannot interleave, but background kernel threads were not audited).
### 2026-11-15 - Crash dump + backtrace
- Done: panic screen shows reason, kernel text range, rbp-chain backtrace; report also to serial; S saves /CRASH.TXT; build makes /KSYMS.TXT (nm); Terminal `ksym ADDR` and `crashlog [full|clear]` resolve names.
- Verified (QEMU): `crash pf` and `crash msg`, backtrace matches addr2line, CRASH.TXT saved and read back, ksym output; make test 18/18.
- NOT verified: saving when the disk driver itself is the crash source, user-mode/SMP crashes, VirtualBox. No general-register dump in the file; no interactive debugger (breakpoints/step).
### 2026-11-15 - Terminal tabs and split view
- Done: the Terminal window holds up to 4 shells. Tab bar with Shell N tabs, x to close, + to add, Split/Merge button; split shows two shells side by side (click a pane to focus). Keyboard: Ctrl+Shift+T new tab, W close, D split/merge, N next tab or pane. Each shell has its own jobs, running program and size (columns/rows follow its pane); background tabs keep running and polling. Closing the last tab closes the window. Verified in QEMU with screenshots (split, typing in both panes, closing a tab, keyboard shortcuts). 18/18 tests + host JPEG test pass.
- NOT verified: window resize/maximize with tabs open (layout code runs, not looked at), a long-running program in a hidden tab, drag-to-reorder tabs (not implemented), tab titles show Shell N only, VirtualBox.

### 2026-11-15 - Progressive JPEG
- Done: image.c decodes progressive JPEGs (DC/AC first and refinement scans, spectral selection, successive approximation, EOB runs, restart intervals, grayscale and 4:4:4/4:2:2/4:2:0; big ones are box-downscaled like baseline). New host regression test (tests/jpeg: the real image.c compiled on the host, 11 PIL-made files compared with PIL's own decoder; progressive output matches the baseline decoder exactly) runs first in `make test`. PROG.JPG added to disk/PICS and viewed in Photos in QEMU (screenshot checked). 18/18 QEMU tests + host JPEG test pass.
- NOT done: arithmetic-coded and 12-bit JPEG, CMYK/Adobe, EXIF orientation; progressive images over ~48 MB of coefficients (about 30 megapixels) are refused. VirtualBox not verified.

### 2026-11-15 - HTTP keep-alive, Music resize
- Done: the kernel HTTP client now speaks HTTP/1.1 and keeps the connection (also TLS) open for the next request to the same host:port within 10 s; it only reuses when the reply length is known (Content-Length or chunked) and the server did not send Connection: close; stale connections fall back to a fresh one. Terminal wget prints "(kept-alive connection)". Test: a host HTTP/1.1 server counts TCP connections: 5 requests (plain, plain, chunked, Connection: close, plain) use exactly 2. Music window is resizable (visualiser, progress bar, volume slider and track list follow; verified by dragging the corner in QEMU). Paint already had resize. 18/18 tests pass in QEMU.
- NOT verified: keep-alive over TLS against a real server, the Browser app fetching many resources through it (uses the same function, not separately exercised), VirtualBox.

### 2026-11-15 - Files: search across subfolders; TLS verification test
- Done: typing in Files now searches the current folder and every subfolder (depth <= 4, 64 folders, 128 hits); hits show "in <folder>"; Open/Enter/Delete act on the hit's real folder (files open in their app with the right directory, folders navigate there). QEMU-tested: "adam" finds PICS/ADAM7.PNG and Enter opens it in Photos (screenshot checked). New test: TLS verification ON against a private CA (RSA + ECDSA leaves, SHA-384 suites, wrong-name cert refused), 17/17 pass.
- NOT verified: deleting a hit inside a subfolder, entering a folder hit that is nested two levels deep (code path written, not exercised), VirtualBox.

### 2026-11-15 - TLS: ChaCha20-Poly1305, AES-256-GCM, SHA-384 suites; https in terminal wget
- Done: ChaCha20-Poly1305 (RFC 8439, integer-only, selftest vector), AES-256 key schedule + GCM, SHA-384 transcript/HKDF/HMAC and a SHA-384 TLS 1.2 PRF. Suites now offered: TLS 1.3 0x1301/0x1302/0x1303 and TLS 1.2 0xC02F/C02B/C030/C02C/CCA8/CCA9. Terminal `wget https://...` works. New test: host `openssl s_server` offering one suite at a time (6 cases: 1.3 ChaCha/AES-128/AES-256, 1.2 ChaCha/AES-128/AES-256), a negative control confirmed the test can fail. 16/16 pass in QEMU.
- NOT verified: certificate verification ON with the SHA-384 suites (tests used `tlsverify off` with a self-signed cert), real internet servers, VirtualBox. NOT done: HelloRetryRequest, session resumption, client certs, revocation, P-256 key share.

### 2026-11-14 - socketpair (AF_UNIX) + clock_getres
- Done: socketpair (53) with two 16 KiB rings, blocking and non-blocking, EOF/EPIPE when the peer closes, shutdown(WR), dup/fork sharing, poll/select/epoll readiness, sendto/recvfrom/sendmsg/recvmsg on it, FIONBIO/FIONREAD, getsockname, SO_TYPE; clock_getres (229, 10 ms). Python asyncio (event loop self-pipe + streams over a socketpair) now runs. Tests unxlx and AIO.PY added; test runner no longer flags the word "Exception" in program output as a kernel panic. 15/15 pass in QEMU.
- NOT done/verified: socket(AF_UNIX)+bind/connect/listen by path, datagram message boundaries (SOCK_DGRAM behaves as a stream), SCM_RIGHTS fd passing, VirtualBox.
### 2026-11-14 - epoll
- Done: epoll_create/create1, epoll_ctl (ADD/MOD/DEL), epoll_wait/pwait in lsys.c; level-triggered; reuses fd_ready/wait_ready so pipes, sockets, listeners work. Test eplx added (13/13 tests pass in QEMU).
- NOT done/verified: EPOLLET/EPOLLONESHOT, nested epoll, more than 32 fds per epoll, VirtualBox.
### 2026-11-14 - Server sockets, /proc, sysinfo
- Done: TCP server sockets. net.c: SYN to a listening port gets a connection slot and a SYN-ACK, the third ACK queues the connection (T_SYNRCVD state, SYN retransmit, stale half-open cleanup after 5 s); NCONN 4 > 8; `tcp_listen/tcp_accept/tcp_lready/tcp_lclose`. Linux layer: `listen`, `accept`, `accept4` (blocking, non-blocking, poll/select readiness), `bind` for TCP, `getsockname` of listening and accepted sockets. `/proc` files generated on open: meminfo, uptime, cpuinfo (real CPUID brand), version, loadavg, self/status, self/cmdline, sys/kernel/{hostname,ostype,osrelease}; `sysinfo` syscall (BusyBox `free`, `uptime` now work).
- Verified (QEMU user networking, host reaches the guest through hostfwd): C test server `srvlx` serves 3 requests incl. a 100 KB reply that matches byte for byte; `python3 -m http.server 8080 &` inside Friday serves the directory listing and README.TXT to the host. `make test` now has 12 checks, all pass.
- NOT done / NOT verified: epoll, AF_UNIX, IPv6; server through a real LAN/VirtualBox NAT or bridged network (only QEMU's port forward tried); only 4 listeners and 7 simultaneous connections; no RST for connections to closed ports; TCP is still stop-and-wait (slow for big transfers); the kernel UI API still has a single stream.
### 2026-11-14 - Automated tests, ksnprintf bug, reboot fallbacks
- Done: `make test` (tests/run_tests.py): boots build/friday.img headless, types into the Terminal via the QEMU monitor, reads the Terminal output from the serial port (new Terminal commands `serial on|off` and `selftest`). 8 cases: kernel self-test (30 checks in src/selftest.c: strings/printf, page allocator, heap, timer/RTC, FAT32 create/read/long names/20 KB multi-cluster/overwrite/delete/bad names, block cache, scheduler API) and the Linux programs memlx, cowlx, dpglx, thrlx, python, lua, plus background job completion. New test programs in tests/linux (cowlx.c, dpglx.c; binaries in disk/BIN). tests/README.md explains how to add cases.
- Bug found by the new self-test and fixed: `ksnprintf` hung forever when a `%s` argument was longer than the buffer (the PUT macro did not evaluate `*s++` once the buffer was full). It could freeze any code that formats a long string into a small buffer.
- Reboot: new fallbacks. `reboot` now tries the keyboard controller, then the ACPI reset register (FADT RESET_REG), then port 0xCF9, then a triple fault, instead of hanging when the first method does nothing (real PCs). Shutdown first asks the firmware to enable ACPI (SMI) if SCI_EN is not set. Terminal test hooks `reboot 1|2|3|4` (kbd / ACPI / CF9 / triple fault).
- Verified (QEMU q35): all four reboot methods restart the OS (second boot message seen on serial); `make test` 8/8; shutdown unchanged. NOT verified: any of it on a real PC or VirtualBox (the point of the fallbacks), SMI ACPI-enable path (QEMU already has SCI_EN set), the tests only see QEMU behaviour.
### 2026-11-13 - Demand paging + faster page allocator
- Done: anonymous `mmap` (not MAP_FIXED, prot != 0), the `brk` heap and the stack (now up to 8 MiB, was a fixed 512 KB; 32 pages mapped at exec) get their frames on first touch. A not-present page-fault in such a range is repaired by `lproc_demand_fault()` (called from `pf_try`), mapping a zeroed page plus the rest of its 64 KiB block (fault-around, because exceptions are slow under emulation). Per-process table of up to 48 lazy mmap ranges; munmap/mremap trim or split it (a full table maps the range eagerly instead). Syscall buffers in lazy ranges are populated by `uok()`, and kernel-mode faults on them are repaired too. fork copies the table; execve clears it. A 300 MB mmap now works in a 512 MB VM when only touched pages are used.
- Also fixed a hotspot found on the way: `pmm_alloc_contig` rescanned the bitmap from 1 MiB on every call (quadratic). It now starts at a free-page hint and skips fully used bytes; memlx (20 x 64 MB) finishes in a few seconds, cowlx child 1620 ms > 380 ms.
- Verified (QEMU): new `dpglx` (300 MB lazy mmap touched every MB and zero-filled, read() into an untouched page, 3 MB deep recursion, 40 MB malloc, munmap hole inside a lazy range, fork with lazy pages), memlx, forklx, thrlx, siglx, cowlx, Python HELLO.PY, ash subshell; RAM in the top bar identical (61 MB) after repeated runs.
- NOT done / NOT verified: lazy ELF bss/segments and file-backed mmap, MAP_GROWSDOWN, stack guard checks beyond the 8 MiB limit (overflow is killed as before), memory pressure with overcommit (a process can map more than RAM and then be killed on touch), VirtualBox/real PC, exceptions while the fault handler itself runs out of memory.
### 2026-11-13 - Copy-on-write fork
- Done: fork now copies only the page tables and shares data frames read-only (software PTE bit 9 = COW, 1-byte per-frame owner counter in vmm.c). First write (from user code or from the kernel writing into a user buffer; CR0.WP is forced on) faults; a new page-fault stub in cpu.asm saves all registers and calls `pf_try()`, which gives the writer its own copy, or just makes the page writable again when nobody else shares it. Frames are freed by the last owner (munmap, exit, execve all go through `frame_release`). If the counter is full or the table could not be allocated, fork falls back to copying that page.
- Verified (QEMU): forklx, memlx, thrlx, siglx-style tests unchanged, Python HELLO.PY, ash subshell. New test `cowlx` (32 MB buffer): child rewrites half, parent's data stays intact, parent writes while child lives, 20 forks in a row, fork() itself took 10 ms. RAM figure in the top bar is identical (61 MB) before and after three runs, so no frame leak.
- NOT done: demand paging (mmap/brk/stack are still allocated eagerly; needs per-process region tracking). I did not measure the old eager fork for comparison. NOT verified: VirtualBox/real PC, a program with more than 250 forks sharing one frame (falls back to copy, untested), MAP_SHARED mappings (none exist), kernel code writing user memory through the HHDM alias (execve/ELF load only write fresh pages).
### 2026-11-13 - Process priorities
- Done: scheduler is no longer plain round-robin. Each thread has a virtual run time that advances 1 / 2 / 8 per timer tick for High / Normal / Low, and the ready thread with the smallest value runs (CPU share about 8 : 4 : 1). Woken/continued/new threads start at the current minimum, so sleeping gives no burst. Timer ticks keep the current thread while it is still the most deserving; voluntary `schedule()` always yields. Children inherit priority. Tasks app has a PRIORITY column (click to cycle Low > Normal > High). Linux `setpriority`/`getpriority` map nice >= 5 to Low, <= -5 to High (so BusyBox nice/renice style calls work through the syscalls).
- Verified (QEMU): two `spin` programs get equal shares at Normal (3.7 s each in 10 s with the GUI thread); with one High and one Low over 10 s: High +6.79 s, kernel/GUI (Normal) +3.39 s, Low +0.84 s. Desktop stayed responsive.
- NOT verified: nice/renice applets (the syscalls are untested from a Linux program), real PC/VirtualBox, kernel threads (only user threads can be changed in Tasks), a High program can still slow the GUI to about a third of the CPU.
### 2026-11-13 - Terminal job control
- Done: scheduler can stop/continue a process (`sched_stop_priv`, `lproc_stop`); Terminal keeps up to 4 jobs per window, each with its own tty. Ctrl+Z (when the program has ISIG) stops the foreground program, `NAME args &` starts one in the background, `jobs`, `fg [N]`, `bg [N]`, `kill %N`. Background output is printed above the prompt you are typing; "Done (exit N)" notice when a job ends. Closing the window kills all its jobs. Stopped threads show as "stopped" in Tasks.
- Verified (QEMU): `sleep 4 &` then Done notice, Ctrl+Z on a foreground sleep, jobs, bg, fg, kill %2, Ctrl+C after fg.
- NOT done / NOT verified: no setpgid/tcsetpgrp/SIGTSTP/SIGCONT for programs (a program cannot catch Ctrl+Z, ash inside the Terminal still has no job control); a background job that reads input just waits (no SIGTTIN); sleep timers keep running while stopped; stopping a thread inside a kernel lock was not stress-tested; CPU-bound stop not measured; VirtualBox not tried.
### 2026-11-13 - Block cache
- Done: 4 MiB (8192 sectors) write-through cache in src/disk.c above AHCI/NVMe/USB backends; flushed on disk switch; generation counter stops stale fills racing with writes; `cache` command prints hits/misses.
- Verified (QEMU): boot OK, Python runs twice, idle misses stay flat (39 misses at idle).
- Honest result: hit rate is only ~2% on bulk reads (Python run: 1072 hits / 47040 misses) because those are unique sequential sectors and the file cache already catches repeats. Benefit is mainly metadata/FAT re-reads. No speed gain measured. NOT verified on VirtualBox/real PC.
### 2026-11-13 - Kernel panic screen
- Done: src/panic.c. A kernel exception now shows a full-screen panic (title, exception name, vector/error, RIP, RSP, RFLAGS, CR2, CR3, decoded page-fault bits, top of stack, process id, uptime) drawn straight on the hardware framebuffer with the 8x16 font, plus the same line on serial. Press R to restart. `kpanic("msg")` is available to kernel code. Terminal command `crash [ud|pf|div|msg]` triggers it for testing (really stops the OS). User-mode faults still only kill the process.
- Verified in QEMU: `crash pf` (page fault, decoded bits), `crash div` (divide error), R key reboots; `addr2line -e build/kernel.elf -f <rip>` resolves the RIP to t_exec in apps.c.
- NOT verified: double fault / stack overflow case (panic runs on the same stack), `crash ud` and `crash msg` screens, USB keyboards (R is read from the PS/2 port only), VirtualBox/real PC.

### 2026-11-13 - Paint is resizable
- Done: Paint window can be resized (grip bottom-right, up to 1280x720 canvas); drawing, Clear and Save follow the visible size (Save writes a correctly padded BMP of that size). Content kept when the window shrinks then grows.
- Verified in QEMU: grew the window by drag, drew in the new area, Save wrote PAINT.BMP 770x390 (white + black pixels). 
- NOT verified: maximise button, shrinking below the toolbar width (minimum is 522 px), VirtualBox/real PC. Music resize still open.

### 2026-11-13 - Personalisation extras (the "Sab" list)
- Done: Settings panes now scroll (mouse wheel, thin indicator) so they can grow. Appearance: Preset (Default, Sakura, Midnight, Ocean, Mono) and Custom colour (hue strip, saved as accent=8 + custom=). Date & Time: Time format 24h/12h (top bar, lock screen, clocks, Settings). Desktop & Dock: Window animations (open: grow + fade, 140 ms). Wallpaper: Change automatically (every 1/5/30/60 min through scenes + /PICS pictures, or By time of day: Stars <07, Depth 07-16, Sunset 16-19, City 19-23, Stars). Automatic changes are not written to disk; your chosen wallpaper stays saved. New keys in /SYSTEM.CFG: ampm, anim, wpauto, custom.
- Verified in QEMU: Midnight preset (dark, purple, Stars), custom hue click saved (accent=8, custom=15902504) and recoloured the calendar, 12-hour top bar "1:35 AM", time-of-day switched Depth -> Stars at 01:35, 1-minute slideshow switched Depth -> Aurora, windows still open with animation on.
- NOT verified: mouse-wheel scrolling (QEMU harness cannot send a wheel), the animation itself by eye, slideshow with /PICS pictures, 30/60 min intervals, Sakura/Ocean/Mono presets, Time format drop-down by click (the config route was tested), VirtualBox/real PC.
- NOT DONE on purpose: dock on the left/right (the dock layout, magnification, auto-hide, hit tests and window clamping all assume the bottom edge: a rewrite, not a setting), Devanagari font (needs a Devanagari font file and a text shaper; the whole text system is 7-bit ASCII), draggable/new widgets, title-bar style.

### 2026-11-12 - Personalisation M7: Installer app + first-boot Setup wizard
- Done: src/setup.c. "Installer" app (launcher, and Settings > Storage > Open Installer): Welcome, disk picker (never the boot disk), account (name, optional password), appearance/accent/wallpaper, time zone + keyboard, erase confirmation (red), progress (inst_step in poll), done + Restart. First-boot "Setup" wizard (a centred window, not true full-screen) opens once while /SYSTEM.CFG has no setup=1; every choice is applied live; Skip setup supported. Installer now writes darkmode= and setup=1 to the target. Keyboard: Enter/Tab, Up/Down in the disk list.
- Verified in QEMU: wizard appears on a fresh image; clicks and live preview (Dark, green accent, Sunset); keyboard-only run saves user=Pruthvi and setup=1, wizard gone on next boot; Installer installed onto a second 600 MB SATA disk (about 60 s), target SYSTEM.CFG has user/wallpaper/accent/tz/kbd/darkmode/setup, and the target disk boots alone without the wizard.
- NOT verified: password step end to end, UK/Dvorak or time-zone changes in the wizard, installing onto NVMe/USB disks, a failed install path, VirtualBox/real PC. Existing disks without setup=1 will show the wizard once.

### 2026-11-12 - Personalisation M6: pointer, sounds, lock screen, startup screen
- Done: Accessibility: Pointer style (Classic/Inverted/Accent) and size (Normal/Large, 2x). Sound: System sounds master (gates every beep()), Click, Notification, Startup sound. Lock Screen: Show clock, Show user name (initial avatar + name), Background Dim/Dark, Lock when idle (Never/1/5/15 min, only with a password). Power: Startup screen Text/Logo (splash with progress bar). New integer settings are table-driven (`nkeys[]` in theme.c) and saved in /SYSTEM.CFG.
- Verified in QEMU: pointer Accent+Large drawn and saved (cursor=2, cursorsz=1); Sound pane rows; lock screen shows clock/avatar/name (lock clock hidden when desktop big clock is already visible and background is Dim); build warning-free; boots with splash code.
- NOT verified: any sound (QEMU has no audio), idle auto-lock timing, Dark lock background, Inverted pointer, splash appearance (too short to capture), VirtualBox/real PC.

### Settings: drop-downs instead of switches (2026-11-12)
- DONE: every On/Off switch in Settings is now a drop-down select (Off / On): notifications, system file protection, dock magnify, hide dock, depth wallpaper, widgets, big clock, reduce transparency. Click opens a list under the box (Esc or a click outside closes it). The widget is generic (`dropdown()` in settings.c) and can be used for the multi-choice rows too.
- VERIFIED (QEMU): list opens, picks apply and are saved (dock magnify Off -> magnify=0 in SYSTEM.CFG).
- NOT verified: VirtualBox; keyboard navigation of the list; lists near the bottom edge flip upward (not seen on screen).


### Personalise M5: fonts, text size, widgets, desktop icons (2026-11-12)
- DONE (Settings > Appearance / Desktop & Dock, saved in /SYSTEM.CFG): Font (Inter default, Carlito = Calibri-like, DejaVu Serif, DejaVu Sans Mono; generated by `tools/genfonts_alt.py` into `src/fonts_alt.c`, mapped inside gfx_text so every app follows), Text size Default/Large, Clock widget Off/Analog/Digital, System widget on/off, Calendar widget on/off (hidden widgets leave no gap), Big clock on/off, Desktop icon size Hidden/Small/Medium/Large.
- Text size Large and the top bar / widgets / Settings window: these keep the default size (fixed layouts), only the font family applies there. Large text can make dense apps (Sheets, Terminal) crowded.
- VERIFIED (QEMU): all four font families render; Large text; digital clock widget; hiding System widget moves the calendar up; icon size Large; all persist across reboot.
- NOT verified: VirtualBox; every app with every font (line heights are not re-flowed; a few labels may clip with Carlito/Serif/Mono).
- NOT done: Devanagari / Hindi / Marathi font (needs Unicode glyph tables + UTF-8 text, planned for the language work), moving widgets by dragging, new widgets (weather, notes, to-do), 12/24 hour clock.


### Personalise M4: windows, glass, top bar, dock (2026-11-12)
- DONE (all in Settings > Appearance and Desktop & Dock, saved in /SYSTEM.CFG): window corner radius (Square/Small/Medium/Large), window shadow (Off/Soft/Strong), glass blur (Off/Normal/Strong; Off is faster on slow PCs), top bar (Glass/Solid/Clear), dock icon size (Small/Medium/Large), hide dock automatically (shows when the mouse touches the bottom edge).
- FIXED: top bar date showed "RAM xx MB" after the first frame (shared text buffer).
- VERIFIED (QEMU): corners Large, shadow Strong, blur Off, top bar Solid, dock Large, auto-hide hides and re-shows; settings persist across reboot.
- NOT verified: VirtualBox; Strong blur on slow machines; dock Large with many windows.
- NOT done: dock position (left/right), button style, window animations.
- RULE: every new feature with options gets a row in the matching Settings pane (see PERSONALISE_PLAN.md).


### New Settings app, Apple/Windows style (2026-11-12)
- DONE: `src/settings.c` rewritten: left sidebar (search box + 18 categories with small mono icons) and a detail pane of neutral white cards. Accent colour only on switches/selections. Replaces the old Personalise window.
- Panes: Network (status, MAC, IP, mask, router, DNS), Bluetooth (honestly "not available"), Display (resolution), Sound (volume slider, test), Notifications (on/off), Appearance (Light/Dark/Auto + 8 accent dots), Wallpaper (6 built-in + /PICS + fit), Desktop & Dock (depth wallpaper, dock magnify), Lock Screen (password, lock now), Privacy & Security (system file protection), Users (name, editable), Date & Time (time zone in 30 min steps, applied to every clock/date), Language & Region (keyboard layouts US / UK / Dvorak), Accessibility (reduce transparency), Storage (disks + RAM), Power (restart / shut down), Developer (voice bridge), About.
- New in the kernel: time zone (`tz_min`, rtc_get/rtc_date return local time), keyboard layouts (kbd.c), reduce-transparency flag (gfx_glass), notification switch, user name. All saved in /SYSTEM.CFG (accent, darkmode, wallpaper, wpfit, wpfile, user, tz, kbd, depth, magnify, notify, reducet; unknown lines are kept).
- VERIFIED (QEMU): all 18 panes render; time zone +6:00 shifts the clock and survives a reboot; name edit; Dvorak typing (qwerty keys give ',.pyf); wallpaper/dark/accent still work.
- NOT verified: VirtualBox/real PC; sound slider and Test sound (QEMU has no audio device); Restart/Shut down buttons (not clicked); reduce transparency visually; UK layout; no 12/24 hour switch yet (clock is 24 h); Wi-Fi and Bluetooth do not exist in the OS (the panes say so).


### Personalise M3: dark mode (2026-11-12)
- DONE: Appearance Light / Dark / Auto (dark 19:00-07:00 by RTC) in Personalise > Colour; saved as `darkmode=` in /SYSTEM.CFG (installer's `dark=` is still read).
- HOW: every window is drawn with the LIGHT palette, then `theme_dark_filter()` ("smart invert") maps the window surface: neutral greys inverted, light pastels darkened keeping hue, saturated colours kept, white text on buttons kept (marker `COL_TXT_W` 0x00FFFFFE, plus a short-run heuristic), tinted near-black kept. So ALL apps (also your u_*.c) get dark mode with no code change. Apps skipped (already dark or picture-based): Terminal, Photos, Pixel Art, Browser, Music, Piano, Sound Lab, Breakout, Snake, Tetris, 2048, Minesweeper, Chess, Code (list `no_dark[]` in theme.c).
- For your apps: use `COL_TXT_W` for white TEXT on coloured buttons (0x00FFFFFF is treated as a background and gets inverted).
- VERIFIED (QEMU): Personalise, Settings, Sheets, About, Tasks, Notepad, Photos window; persists across reboot.
- NOT verified: VirtualBox; Auto switching at 19:00/07:00; every app (some small light patches inside apps may stay light or look odd, tell me which); desktop widgets/dock/top bar stay as they are (glass).
- NOT done yet (M3 plan): custom RGB accent, presets (Sakura/Midnight/Ocean/Mono), title-bar style.


### Personalise M2: wallpaper picker + anime scenes (2026-11-12)
- DONE: `src/wallpaper.c`: 4 original anime-style scenes drawn by code (Sakura, Night city, Sunset, Starry sky; no copyrighted characters) + "My picture" from `/PICS` (PNG/JPG/BMP) with Fill / Fit / Stretch / Center. Personalise window now has tabs Colour / Wallpaper (6 built-in tiles, picture pills with paging). Saved in /SYSTEM.CFG (`wallpaper=`, `wpfit=`, `wpfile=`; installer uses the same `wallpaper=` index 0-6).
- VERIFIED (QEMU): all 6 built-ins, picture wallpaper (ADAM7.PNG), selection persists across reboot; the depth-clock leak when leaving the Depth wallpaper is fixed.
- NOT verified: VirtualBox/real PC; big JPEGs (progressive JPEG is unsupported by the decoder); scene render time on a slow PC (Starry sky takes a few seconds in QEMU's slow emulation).
- NOT done yet (still in M2 plan): slideshow, time-of-day wallpaper, separate lock-screen wallpaper, animated sakura/rain.


### Personalise M1: theme core + accent colour (2026-11-11)
- DONE: `src/theme.c`: runtime theme (accent index 0-7, dark flag), `/SYSTEM.CFG` load/save (installer keys user/tz/kbd/wallpaper are kept), `theme_apply()` repaints the desktop. COL_WIN/SIDEBAR/INK/INK2/LINE/PILL are now runtime; new `COL_ACC`/`COL_ACC_D` follow the accent. `COL_BLUE`/`COL_BLUE_D` stay FIXED (usable in static tables). In your `u_*.c` replace COL_BLUE by COL_ACC where you want the accent to apply.
- DONE: "Personalise" window (Settings > Personalise button): 8 accent swatches + live preview.
- VERIFIED (QEMU): window opens, pink applied to buttons/calendar, SYSTEM.CFG = accent=2, survives reboot.
- NOT verified: VirtualBox. Dark mode is in the struct but has NO UI yet (apps have hard-coded light colours; audit is M3).


### Installer engine (2026-11-11)
- DONE `src/install.c` + multi-disk layer (`disk.c`): SATA (up to 4 ports, IDENTIFY capacity), NVMe and USB sticks are listed; Terminal `disks` shows them. Installer writes GPT + FAT32 ESP (32 GB cap) on another disk, copies every file (long names kept, so limine.conf works), writes /SYSTEM.CFG (user, wallpaper, accent, tz, kbd, dark) and optional LOCK.CFG. It refuses the disk Friday OS runs from and disks under 200 MB. Test command: Terminal `install <disk> [username]` (blocking). The windowed Installer app and first-boot wizard are NOT built yet.
- AHCI driver now handles several SATA disks; boot probes every SATA port for the Friday volume (also helps real PCs with 2 disks).
- VERIFIED in QEMU: 128 MB boot disk -> blank 512 MB SATA disk: fsck.fat clean, all 67 files byte-identical to the source (diff -r), SYSTEM.CFG written, the new disk boots ALONE under OVMF (Limine -> kernel) and the lock screen works there. Refusal of the boot disk verified.
- NOT verified: VirtualBox, real PC, NVMe or USB targets (code path shared, untested), password written by the installer, disks larger than 32 GB (partition capped), 4K-sector disks, installing while booted from USB (disk_scan path for NVMe).
- Personalisation (wallpaper picker, anime scenes, accent/style, dark mode, fonts/widgets) is the next milestone; the installer wizard will reuse it.

### Lock screen + login, Sheets rules in .xlsx (2026-11-11)
- DONE lock screen: `src/lock.c`. Settings > Security: "Lock screen password" (Set / Change; typed twice, empty = remove) and "Lock now". Ctrl+Shift+L locks from anywhere. With a password set, Friday OS starts at the lock screen (login). Password is stored salted + 2000x SHA-256 in /LOCK.CFG (48 bytes). All keys and mouse are swallowed while locked, wm_launch is ignored. 3 wrong tries start a wait (5 s, 10 s ... up to 30 s). Esc cancels the set-password dialog.
- FORGOT THE PASSWORD: delete LOCK.CFG from the disk with another OS / mtools (`mdel -i friday.img@@1048576 ::/LOCK.CFG`). There is no other recovery.
- Settings window made more compact (Security section added, still fits above the dock).
- DONE Sheets: conditional-format rules are now written to .xlsx (cellIs greater/less/equal, containsText, containsBlanks, 3-colour scale, fills as dxf) and read back from .xlsx files made by Excel/openpyxl (cellIs, containsText, containsBlanks, colorScale; other rule types are skipped).
- VERIFIED in QEMU: password set (mismatch is rejected), Ctrl+Shift+L, wrong password message, correct password unlocks, fresh boot starts locked and unlocks; LOCK.CFG is on the disk (48 bytes). Sheets: 3 rules saved as T.XLSX, openpyxl reads them with the right ranges/operators/colours, reopening T.XLSX in Sheets shows the same colours; an openpyxl file with lessThan + equal("ok") rules shows the right cells highlighted.
- NOT verified: VirtualBox, real PC, the wait after 3 wrong tries (code only), real Excel/LibreOffice opening our .xlsx (openpyxl is the only reader tried), Excel "expression" rules (e.g. blank via LEN formula) are NOT imported, rules on several ranges per element use only the first range. Lock screen is not a security boundary against someone with the disk (files are not encrypted).
- INSTALLER (scoped, NOT started): needs (1) write a GPT + FAT32 ESP to a second disk with disk_write (mkgpt/mkfs logic from the Makefile in C), (2) copy /EFI /boot /BIN /LIB /PY limine.conf from the running disk, (3) a "which disk" picker with a big confirm (it erases the disk), (4) test with a second QEMU disk. About 2 days of work; the USB-stick boot + NVMe/AHCI drivers already exist, so it is feasible.

### Real-PC debugging aids (2026-11-10)
- DONE: kernel log is also kept in RAM (16 KB). Terminal `bootlog` shows it, `bootlog save` writes BOOTLOG.TXT to the disk (so a real PC without serial can report what happened). `BOOT_ON_REAL_PC.md` guide (Rufus/dd, BIOS settings, what works, what to report).
- VERIFIED in QEMU: `bootlog` and `bootlog save` (file present on the image). NOT verified: on real hardware.

### USB mass storage (2026-11-10)
- DONE: bulk-only transport + SCSI (TEST UNIT READY, REQUEST SENSE, READ CAPACITY, READ/WRITE(10)) in `src/xhci.c`, stall recovery (reset endpoint, set dequeue, clear halt). `storage_init()` falls back to USB if no SATA/NVMe disk holds the Friday FAT32, so a real PC booted from the stick can read and write its own files. `xhci_init()` now works before interrupts are on (port-80 delay) and is idempotent.
- VERIFIED in QEMU: boot with ONLY `-device qemu-xhci -device usb-storage` (no SATA/NVMe): storage ready, wget writes a file that persists, python3 + HELLO.PY run, USB keyboard works. Normal AHCI boot and USB keyboard/mouse still fine.
- NOT verified: a real USB stick / real xHCI (stick on a USB 2 port, behind a hub = NOT supported, UAS-only sticks = NOT supported, 4K-sector devices refused), VirtualBox (needs the stick attached via USB 3 controller), speed on large files (32 KB per command).

### NVMe + multiple TCP connections (2026-11-10)
- DONE NVMe: `src/nvme.c` (admin + 1 I/O queue, polled, PRP lists, 64 KB bounce buffer). `src/disk.c`: `storage_init()` tries AHCI then NVMe and keeps the controller that has the Friday FAT32; `disk_read/disk_write` dispatch to it.
- DONE TCP: net.c connection table (4 slots). Slot 0 = kernel API (wget, TLS, browser, one stream). `tcp_open/tcp_h*` handles for Linux sockets (3 at once); lsys.c uses them.
- VERIFIED in QEMU: boot from `-device nvme` (storage ready), wget writes a file that persists in the image, python3 (big binary, PRP lists) + HELLO.PY run; AHCI boot still fine; Python opens 2 sockets at the same time and gets both pages; native wget still works.
- NOT verified: real NVMe SSD (4K-sector drives are refused, namespace other than 1), VirtualBox NVMe, two native (kernel) streams at once (still one), TLS while Linux sockets are open.
- IMPORTANT GAP found: booting from a USB stick on a real PC, the OS has no driver for the stick itself, so it cannot read its files. Needs a USB mass-storage driver on top of xHCI (or a RAM disk loaded by Limine). Listed as next critical item.

### USB xHCI keyboard + mouse (2026-11-10)
- DONE: `src/xhci.c` (polled, no interrupts): BIOS handoff, controller reset, command/event rings, port reset, enable slot, address device, config descriptor parse, Configure Endpoint, boot-protocol HID keyboard and mouse, software key repeat. Terminal command `usb` lists found devices. Hooks: `kbd_inject`, `kbd_set_mods`, `mouse_move`; `xhci_init()` after `sti`, `xhci_poll()` in the main loop.
- FIXED (real-PC bug): kbd_init and mouse_init looped forever when there is no PS/2 controller (port reads 0xFF). Now bounded; no-PS/2 PCs boot.
- VERIFIED in QEMU (`-machine q35,i8042=off -device qemu-xhci -device usb-kbd -device usb-mouse`): enumeration log, typing with Shift, `usb` command, mouse move + click (maximize). Also re-checked normal QEMU with PS/2 and no xHCI.
- NOT verified: VirtualBox xHCI, any real controller (Intel/AMD/ASMedia quirks), key repeat visually, devices behind hubs (NOT supported: many front-panel ports and some keyboards use hubs), USB 3 ports, hot-plug, wheel, laptop touchpads (I2C, not USB), usb-tablet.

### Sheets v0.6 conditional formatting + Code editor languages + Files routes (2026-11-10)
- DONE Sheets: new "Rules" menu. Highlight > / < / = / contains the ACTIVE cell, blank cells, red-yellow-green colour scale, clear all. Covers the selection, or the whole column if one cell is selected. Up to 16 rules, newest wins, evaluated while drawing (cells untouched). Saved in the native .FSH file (`@CF` lines) and in undo.
- DONE Code editor: JSON (keys/values/true/false/null), Makefile (also name `Makefile`), Shell (.sh), Markdown (# headings). Files opens .JSON/.MK/.SH/Makefile in Code.
- Files: protected delete now shows "protected system file (Terminal: sysprot off)" (verified in QEMU on CA.PEM).
- VERIFIED in QEMU: > rule colours, colour scale, Ctrl+Z restores previous rule then none (native save/load round trip), JSON highlight from Files.
- NOT verified: =, contains, blank rules visually in QEMU; Makefile/Shell/Markdown colours; rules in xlsx export (NOT exported - native format only); VirtualBox.

### System file protection (2026-11-10)
- DONE: `src/sysprot.c`; check inside `fs_write_file/fs_delete/fs_mkdir`, so Files, editors, Terminal and Linux programs are all covered. Protected: /EFI, /boot, /LIB, /PY (all subfolders), limine.conf, CA.PEM, APPS.TXT, PKGS.TXT, folders BIN/LIB/PY/EFI/boot, and BUSYBOX, PYTHON3, LUA in /BIN. New files in /BIN (fpkg install) and everything else stay free.
- Terminal: `sysprot` (status), `sysprot off|on` (RAM only, back ON after reboot). Files shows "protected system file (Terminal: sysprot off)". Linux programs get EACCES (Permission denied). pkg registry, fpkg install/rm bypass it internally.
- VERIFIED in QEMU: `rm /limine.conf` and `rm /CA.PEM` -> Permission denied; after `sysprot off` rm works; python3 still starts (exit 0).
- NOT verified: Files-window delete message and editor save-over-protected in QEMU (compile only); fpkg install/pkg after protection; VirtualBox.

### 2026-11-10 FIX: kernel panic when opening a .pptx with pictures - src/fmt_pptx.c
- BUG (found in QEMU, caused by my pictures code in Slides v0.4): ksnprintf in the kernel has no `%.*s`, so importing a pptx that contains pictures crashed the kernel (page fault, red panic screen). Host tests did not show it because the host shim uses libc snprintf. Fixed by copying the folder prefix by hand. The VDIs delivered since Slides v0.4 (pictures) have this bug when you open a .pptx WITH pictures; use this VDI instead. Rule for me: ksnprintf supports only %s %d %u %x %c %% with 0-padding / width and the l prefix; nothing else (grep found no other use).
- Verified in QEMU after the fix: Files > /BIN/P.PPTX (2 slides, PNG + JPEG pictures, made on the host) opens in Slides from Files: both slides loaded, the red/blue picture is shown on slide 1, grey blocks in the thumbnails. This also verifies the Files > Slides route.
- NOT verified: Files > Writer / Sheets routes (compile only), VirtualBox.

### 2026-11-10 Files opens documents and code in their own apps - src/files.c, w_writer.c, w_sheets.c, w_slides.c
- DONE: double-click / Open in Files now sends .DOCX .FWD to Writer, .XLSX .FSH .CSV to Sheets, .PPTX .FSL to Slides (file already loaded) and .C .H .CC .CPP .HPP .PY .LUA .JS .ASM .S .INC (up to 64 KB) to Code. Before this, a .DOCX double-click opened binary garbage in Notepad. .TXT / .MD etc. still go to Notepad. Images, WAV, HTML, ELF unchanged.
- Verified in QEMU: Files > BIN > double-click HELLO.PY opens Code with Python colours (481 chars). 
- NOT verified: the Office routes in QEMU (same cb_open path as the apps' own Open dialog, which was tested earlier, but the Files route itself only compiled), VirtualBox.
- Housekeeping: checked the disk image: no test files left in it (the PICS match was the real folder); it was rebuilt from scratch for this VDI anyway.
- Next: Sheets conditional formatting, Sheets/Writer more export checks, or merge Pruthvi's next zip.

### 2026-11-10 Code editor v0.1 (new app "Code") - src/w_code.c, kernel.h, wm.c, desk.c
- DONE: new app Code (launcher: type "Code"; no dock icon). Built on the Notepad text engine: line numbers + current-line highlight, syntax colours for C/C++ (.C .H .CC .CPP .HPP), Python, Lua, JavaScript, assembly (keywords, types/constants, strings, comments incl. /* */ and Python triple quotes, numbers, #preprocessor, function calls), tabs drawn 4 wide, horizontal scroll, auto-indent on Enter (+4 after { ( [ or Python ':', splits {} pairs), closing bracket steps back one level, Tab inserts 4 spaces or indents the selected lines, Shift+Tab / Edit > Unindent, Ctrl+K toggles line comments (selection aware), Find (Ctrl+F; Enter = next; type :42 to jump to line 42), Save / Save As / Open, 64 KB limit, Run (Ctrl+R or File > Run) for .PY and .LUA: saves, opens a Terminal and runs `python3 /NAME` or `lua /NAME` (file must be in / or a top-level folder). New unsaved file is treated as C and saves as MAIN.C.
- Verified in QEMU: typing C code gives the right colours and auto-indent; closing brace dedent; Ctrl+F ":2" jumps; Ctrl+K comments a line; Edit > Unindent works; Python file saved as T.PY gets Python colours; Ctrl+R opens Terminal and prints "hi 42" (python3 /T.PY, exit 0); Run on a .C file shows "Run supports .PY and .LUA"; 150-key random fuzz (arrows, Tab, Ctrl+K/Z/Y/A/X/V/F, Esc, text) no crash, no panic in serial log.
- NOT verified: Shift+Tab key itself (QEMU sendkey releases Shift before the key is read; Unindent through the menu works), opening files through Open (dialog code is the same as Notepad), mouse selection with tabs, files over 64 KB, Lua Run, mixed tab/space files, 3 windows at once, VirtualBox. Not done: syntax for Makefile/JSON/HTML/Markdown, bracket matching, multi-file tabs, undo grouping for multi-line indent (one Ctrl+Z per line), Files app still opens text files in Notepad.
- Pruthvi: the Code Editor from the task list is now done on my side, so skip it.
- Next: open code files from Files with Code, or Sheets conditional formatting, or merge Pruthvi's next zip.

### 2026-11-09 Slides v0.5: lines and arrows - src/slides.c, w_slides.c, fmt_pptx.c
- DONE: Insert > Line, Arrow, Flip line / arrow. A line starts new at the middle of the slide (horizontal, 50% wide); drag the corner handle to aim it (down-right), Flip switches to up-right; move by dragging, arrows nudge, Del removes, front/back work. Colour = Fill menu (Fill: none = automatic ink colour for the background). Click tolerance 8 px around thin lines. Thumbnails draw them too. No text inside lines.
- Files: .FSL stores them as normal objects (kind 5/6, flip in the style field). .pptx export writes real connector lines (cxnSp, prst line, 2.25 pt, colour, flipV, tailEnd triangle for arrows); import reads connectors and line shapes from other programs (flipV, arrowheads, colour).
- Verified on host (ASan clean): 4 lines/arrows (flipped, vertical, zero height) roundtrip through pptx and native save; python-pptx lists them as LINE shapes with the right boxes; LibreOffice renders line, red arrow, flipped blue arrow, vertical line correctly.
- Verified in QEMU: Insert > Arrow shows the arrow with head on the canvas (selected, handle) and in the thumbnail; Flip menu entry runs without a problem.
- NOT verified: dragging the handle to make a diagonal line in QEMU, Flip visually (only host render), Line insert in QEMU, colours, undo of line edits, VirtualBox, real PowerPoint. Limits: line thickness is fixed (about 3 px on screen), no dashes, no arrow at the start, bent connectors become straight, flipH from other programs is ignored (arrow may point the wrong way).
- Next: student apps tier, or Sheets xlsx filter/cond. formatting, or merge Pruthvi's next zip.

### 2026-11-09 Sheets v0.5: row filter (Data menu) - src/w_sheets.c
- DONE: Data menu: Filter: rows equal to active cell, Filter: rows containing active cell (both ignore upper/lower case, compare what the cell shows), Filter: hide blank rows (active column), Show all rows. Row 1 (header) always stays visible, rows below the data stay visible so you can keep typing. Hidden rows disappear from the grid, row numbers keep their real values, arrow keys / PgUp / PgDn / mouse clicks / scrollbar / wheel skip hidden rows. Sorting switches the filter off first. New / Open reset it.
- Verified in QEMU: table (Name/Qty, 4 rows), Filter equal on "a" -> rows 3 and 5 hidden, Down arrow goes A2 -> A4 -> A6; Show all rows brings everything back.
- NOT verified: Contains / hide-blank in QEMU, mouse click on filtered rows, selecting a range across hidden rows (copy / clear / fill still act on the hidden rows inside the range), undo / redo while a filter is on (filter is not re-evaluated; it stays as it was), saving (the filter is NOT saved in .FSH/.xlsx, it is a view only), VirtualBox. Not done: per-column dropdown arrows, multi-column filters, filter by number comparison.
- Next: Slides lines/arrows, or the student apps tier, or merge Pruthvi's next zip.

### 2026-11-09 Slides v0.4: pictures (PNG / JPEG) - src/slides.c, w_slides.c, fmt_pptx.c
- DONE: Insert > Picture... opens the file dialog; PNG and baseline JPEG up to 4 MB are placed centred on the slide, keeping their aspect ratio. A picture is an object like a shape: click to select, drag to move, corner handle to resize, arrows nudge, Del removes, Bring to front / Send to back work. Pictures show as grey blocks in thumbnails. Pool limit: 12 pictures and 3 MB per deck; 12 objects per slide (shapes + pictures).
- Files: .FSL now embeds pictures (base64 M lines + P lines), so a saved deck is self-contained. .pptx export writes real ppt/media/imageN.png|jpg parts, <p:pic> with the right rels and content types; import reads pictures from our files and from other programs (same picture used on several slides is stored once). Undo/redo keeps the picture pool, snapshots only store references.
- Verified on host (ASan clean): 3 pictures on 2 slides (PNG + JPEG) roundtrip through pptx (position, size, decoded 120x60, dedupe), native save/load with pictures, snapshot restore keeps pool, missing-picture reference drops the object; python-pptx sees PICTURE shapes with image/png and image/jpeg and sizes 120x60; LibreOffice renders both pictures correctly; a deck made by python-pptx with 2 JPEG slides imports with correct positions.
- Verified in QEMU: Insert > Picture... > pick PIC.PNG from the disk root: red/blue picture appears selected on the canvas and grey in the thumbnail; Delete removes it and Ctrl+Z brings it back.
- NOT verified: Save then reopen a deck with pictures through the Open dialog in QEMU (only host-tested), resize handle / drag of a picture in QEMU, big photos (decode time of a multi-MB JPEG in a VM), progressive JPEG (not supported by the decoder), pictures in present mode, VirtualBox for all of it, real PowerPoint. Not done: crop, rotation, alt text, picture borders, GIF/BMP.
- Orphan pictures (inserted then undone) stay in the pool until New/Open; harmless but they count toward the 12 / 3 MB limit.
- Next: Sheets filter, Slides lines/arrows, or Day-3 LinkedIn post whenever you say "Day 3".

### 2026-11-09 Slides v0.3: shapes and text boxes - src/slides.c, w_slides.c, fmt_pptx.c
- DONE: new Insert menu: Rectangle, Rounded rectangle, Ellipse, Text box (up to 12 per slide), Bring to front / Send to back, Delete object, Fill (none + 7 colours). Click a shape to select it (blue outline + corner handle), drag to move, drag the handle to resize, arrow keys nudge (Shift = fine), Del/Backspace deletes, Enter or click on an already selected shape edits its text (centred in shapes, left in text boxes; Enter/Esc ends). Text menu (bold, italic, size, align, colour) works on the selected shape's text. Text colour is automatic (white/dark depending on the fill). Shapes show in thumbnails.
- Files: .FSL stores objects (O lines). .pptx export writes real shapes (prstGeom rect / roundRect / ellipse, solid fill, text with style, text boxes with txBox) and import reads them back, including shapes from other programs (position scaled to the file's slide size, 4:3 decks work; theme-coloured fills become blue; groups, lines, pictures, connectors are skipped).
- Verified on host: pptx roundtrip of 3 shapes (kind, fill, position, text, style) ASan clean; python-pptx sees AUTO_SHAPE / TEXT_BOX with the right text; LibreOffice renders them correctly (green rounded box, yellow ellipse, red bold text box).
- Verified in QEMU: Insert > Rounded rectangle + text "Hello" (white on blue), Insert > Text box "A note", drag-move with the mouse, Delete key removes a shape, random-key fuzz with 3 shapes + 3 slides does not crash.
- NOT verified: resize by the handle (my scripted click missed the 10 px handle and moved the shape instead - needs a manual try), ellipse and fill colours in QEMU, undo/redo of shape edits, shapes in present mode, VirtualBox for all of it, real PowerPoint. Not done: lines/arrows, shape outlines, images, rotation, grouping, snapping.
- Next: images in Slides (needs picture insert from /U or disk), Sheets filter, or Day-3 LinkedIn post whenever you say "Day 3".

### 2026-11-09 Sheets v0.4: sort (Data menu) - src/sheet.c sheet_sort, w_sheets.c
- DONE: Data menu: Sort A to Z / Z to A by the active column. One cell selected = sorts the whole data area; a range selected = sorts just that range (key = active column). A header row is kept automatically (top row all text and the row below has a number). Stable; numbers before text, empty cells last, text compared case-insensitively. Row formats move with the rows; formulas in the sorted range get their row-relative references shifted so they keep pointing at their own row. Undo/redo works (snapshot).
- Verified on host: engine tests (text sort, header untouched, bold format moves, formula shifted + recalculated, stable descending numeric sort) ASan clean. Verified in QEMU: Name/Qty table sorted A to Z through Data menu, header kept, undo stack taken.
- NOT verified: Z to A in QEMU, sorting a range, undo after sort in QEMU, VirtualBox. Limits: references from OUTSIDE the sorted range to cells inside it are not rewritten (same as a plain row move); no multi-key sort, no filter yet.
- Next: Sheets filter, or Slides images / shapes.

### 2026-11-08 Custom icons for all apps + Slides v0.2 (text styling) - src/icons.c, pkg.c, w_slides.c, fmt_pptx.c
- DONE icons: every launcher app now has its own icon. New src/icons.c draws a gradient tile + vector glyph for all 25 apps in u_apps.c (App Hub, Snake, Calculator, Unit Converter, 2048, Minesweeper, Tetris, Chess, Todo, Pomodoro, Sticky Notes, World Clock, Flashcards, Logic Gates, K-Map Solver, Algorithms, Hex Viewer, Function Plotter, Markdown Notes, Spreadsheet, System Monitor, Contacts, Piano, Pixel Art, Sound Lab) and the packages GDraw, Python, Lua, BusyBox. Hooked into pkg_icon(), so the launcher, App Hub and Packages all use it; unknown names still get the generated letter icon. Built-in apps (Terminal ... Slides) already had icons. Adding an icon for a new app = one line in the ICS table + one glyph case in icons.c.
- DONE Slides v0.2: new Text menu: Bold (Ctrl+B), Italic (Ctrl+I), Bigger / Smaller text, Align (default / left / centre / right), 7 text colours. Applies to the field being edited, or to title + body when nothing is being edited. Text now uses the Writer font family (real bold / italic, sizes follow the slide width). Styles are saved in .FSL (F lines) and in .pptx (run size, b, i, colour, paragraph alignment) and read back from .pptx (python-pptx files too).
- Verified on host: pptx roundtrip keeps styles (ASan clean); python-pptx reads size / bold / italic / alignment / colour; LibreOffice renders the styled export.
- Verified in QEMU: launcher screenshots (all 3 pages) show every icon; Ctrl+I on the title, Ctrl+B on the body, Text menu opens and "Colour: blue" recolours title and body.
- NOT verified: Bigger/Smaller/Align/other colours in QEMU (only built), Ctrl+[ / Ctrl+] are not wired (menu shows no shortcut), VirtualBox for all of it, real PowerPoint. Old .FSL files saved by v0.1 load with default (not bold) title.
- Next: images / shapes in Slides, or Sheets sort/filter.

### 2026-11-08 Slides v0.1 (new app "Slides": slides, on-canvas editing, present mode, .FSL + .pptx) - src/slides.c, w_slides.c, fmt_pptx.c
- DONE: new app Slides (dock icon + launcher). Left thumbnail panel (click to select, wheel scrolls), 16:9 canvas where you click the title or text to edit it on the slide (word wrap, caret, mouse selection, copy/paste/undo inside the box; Tab switches title/text, Esc leaves). Slide menu: new slide (Ctrl+M), new title slide, duplicate (Ctrl+D), delete (Del), move up/down, 3 layouts (title, title + bullets, title only). Design menu: 6 backgrounds (text colour switches automatically) for this slide or all slides. Present mode (Ctrl+P): Right/Down/Space/Enter/click = next, Left/Up/Backspace = back, Home/End, Esc exits. 60 slides max, ASCII text only. Deck-level undo/redo (30 steps), unsaved-changes prompt like Writer/Sheets.
- Files: .FSL (native text), .PPTX by extension in Save As. Open detects .pptx or .FSL.
- Verified on host: pptx export -> import roundtrip (titles, bodies, layouts, backgrounds), ASan clean; python-pptx opens our file and reads all text/layouts; LibreOffice renders it (title slide centred, bullets, dark and blue backgrounds); a deck made by python-pptx (title slide, bullets, title only; curly quotes) imports correctly.
- Verified in QEMU: typing a deck with Ctrl+M / Enter / Tab, word-wrapped bullet, thumbnails, present mode screenshot; Save As DECK.PPTX writes a file that python-pptx reads; 160 random keys do not crash it.
- Bug found while testing in QEMU and fixed: title-slide text was clipped away (wrong vertical check). Note: font_huge only has digits (clock font), so Slides uses font_big as its largest.
- NOT verified: opening a saved deck through the Open dialog, mouse selection/drag inside text, drag in thumbnails, wheel, VirtualBox for everything. Not done: images, shapes, tables, speaker notes, transitions, text styles (bold/size/colour), drag-reorder of thumbnails, real fullscreen present (it fills the window), real PowerPoint not tested (only python-pptx + LibreOffice).
- Next: text styling in Slides (bold, size, colour) + images, or Sheets sort/filter; your call.

### 2026-11-08 Sheets v0.3: cell formatting (bold, alignment, colours, number formats, column widths) incl. .xlsx styles
- DONE: new menus Format (Bold Ctrl+B, Align auto/left/centre/right, Number general / 0 / 0.00 / percent / currency $ / thousands, Column wider / narrower) and Colour (8 text colours, 8 fill colours). Applies to the whole selection, undo/redo covers it. Columns have individual widths (30..400 px, default 90); drag a column-header border to resize. Italic exists in the file format but is not offered in the UI.
- DONE: formats and widths are saved in .FSH (@F / @W lines) and in .xlsx: export writes styles.xml (fonts, solid fills, numFmts incl. "$"#,##0.00, alignment) with s= on cells and <cols> widths; import reads them back (colours are mapped to the nearest palette colour; theme/indexed colours are ignored). CSV stays plain values.
- Verified on host: engine format/number tests ("all ok"); .xlsx roundtrip keeps every format word and column widths; openpyxl reads our styled file correctly (bold, colour, fill, number_format, alignment, widths); a file styled by openpyxl imports with right fmt (bold red on yellow, 0.0% -> 25.60%, #,##0 -> 1,234,568, centre, width 25 -> 175 px).
- Verified in QEMU: Bold via Ctrl+B, Format menu layout, Number: currency ($3.00, $1,234.50, $0.26) and Fill: yellow applied to A1:C3 through the menus.
- NOT verified: dragging a column border (only built), Column wider/narrower, text colours / alignment items in QEMU, opening a saved styled .FSH/.XLSX through the Open dialog, all of it in VirtualBox. Not done: italic in UI, borders, merged cells, fonts sizes, conditional formatting, sort/filter.
- Next: Slides (+ .pptx).

### 2026-11-08 Sheets v0.2: charts, more functions, Excel-style Tab/Enter; file dialog fix
- DONE: Chart menu: Column, Line, Pie chart from the selected range (single cell = whole used range). First row = series names and first column = labels when they are text; up to 8 series x 24 categories; live (updates when cells change); shown in a right-hand panel; the chart definition is saved in the native .FSH file (not in .xlsx / .csv). Undo covers chart changes.
- DONE: new functions SUMIF, COUNTIF (criteria like ">5", "<>x", "apple", 4), VLOOKUP (exact or approximate), IFERROR, LEFT, RIGHT, MID; #N/A error; long text cells shown in full; a leading ' makes text out of "=..." . Tab then Enter returns to the column where the Tab run started (like Excel). Selection average is rounded.
- DONE: file dialog: the prefilled Save-As name is "selected": the first typed character replaces it (before, typing appended to BOOK.FSH).
- Verified on host: engine tests for all new functions + chart save/load roundtrip, ASan clean; perf unchanged.
- Verified in QEMU: column, line and pie chart screenshots look right (pie slices match 120/150/90/200 shares); Tab/Enter data entry; Save As with a typed name "Q1.XLSX" replaces the default and saves.
- NOT verified: opening saved files again through the Open dialog, Export CSV, copy/paste with formula shifting, Fill down, AutoSum, VirtualBox for all of it. Not done: charts inside .xlsx, cell formatting (bold, colours, number formats, column widths), sort/filter, pie percentages / data labels, axis titles.
- Next: cell formatting (bold, alignment, colours, number formats, column width) incl. .xlsx styles; then Slides.

### 2026-11-08 Sheets v0.1 (new app "Sheets": grid, formulas, undo, CSV / native / .xlsx) - src/sheet.c, w_sheets.c, fmt_xlsx.c
- DONE: 26 columns x 500 rows grid, click/drag/Shift+arrows selection, column/row header select, formula bar, typing replaces / Enter edits, Tab/Enter move, copy/cut/paste (formulas shift their relative refs when pasted from Sheets), Fill down (Ctrl+D), AutoSum, Del clears, 30-step undo/redo, selection Sum / Average / Count in the status bar, unsaved-changes prompt (same as Writer), dock icon + launcher entry.
- Formulas (integer maths, 6 decimals, no float): + - * / % ^, comparisons, & text join, SUM AVERAGE MIN MAX COUNT COUNTA PRODUCT ABS INT ROUND MOD POWER SQRT IF AND OR NOT LEN UPPER, TRUE/FALSE, A1 / $A$1 / ranges. Errors: #DIV/0! #REF! #NAME? #VALUE! #NUM! #CYCLE! #ERROR!. Recalculation is an iterative dependency walk (no deep recursion, cycles detected).
- Files: Save/Save As by extension: .FSH (native text), .CSV (values), .XLSX (numbers, text, formulas with cached values). Open detects FSH1 / zip / CSV.
- Verified on host: 60+ engine checks + ASan fuzz of random formulas (no crash), perf (20 edits with a full-sheet SUM 4 ms); .xlsx export opens in openpyxl (formulas and cached values correct) and LibreOffice; .xlsx files made by openpyxl and re-saved by LibreOffice import correctly (strings, numbers, sci-notation, formulas).
- Verified in QEMU: Sheets opens from the bridge, typing numbers/formulas gives correct results (SUM, A1*A2+0.5), selection stats, Save As dialog + save clears the "*", Ctrl+Z undo restores a value.
- NOT verified: Open (file dialog) of FSH/CSV/XLSX inside the GUI, Export CSV, copy/paste with formula shifting, Fill down, AutoSum, VirtualBox for everything. Known gaps: no cell formatting (bold, colours, number formats, column widths), no charts, no sort/filter, Excel functions outside the list above show #NAME? (VLOOKUP, SUMIF, DATE, ...), text is ASCII only, one sheet per file, the Save As dialog keeps the default name in the box so typing appends to it (delete it first).
- Next: charts + cell formatting (bold, alignment, number format, column width), more functions (SUMIF, COUNTIF, VLOOKUP), then Slides.

### 2026-11-07 VirtualBox test by Pruthvi of the Writer v0.4 VDI (reported "sab theek chala" + "shutdown ab kaam karta hai")
- VERIFIED in VirtualBox: ACPI shutdown fix (VM powers off, no freeze); Writer .docx open/save, PDF export and the unsaved-changes prompt worked (he reported no problems).
- STILL UNKNOWN: sound on VirtualBox (he did not report it this time; `audio` terminal command output never received), launcher scroll with 41 apps, file-dialog subfolders.

### 2026-11-07 Writer v0.4: unsaved-changes prompt (+ new `can_close` hook in window_t)
- DONE: closing the Writer, File > New or File > Open with unsaved changes shows "Save changes to X?" with Save / Don't save / Cancel (mouse, Enter = Save, Esc = Cancel). Save with no name opens the Save As dialog and then continues the pending action. New generic hook `window_t.can_close` (wm title-bar close button calls it; return false to veto, then set `close_req` to close later) - other apps can use it.
- Verified in QEMU: type text -> click red close button -> prompt appears; "Don't save" closes the window and leaves the other windows alone.
- NOT verified: Save button path (named file and Save As dialog then close), Cancel/Esc, New/Open prompts, VirtualBox. Close via Ctrl+W / terminal `close` command / bridge CMD_CLOSE bypasses the prompt (wm_close directly).
- Next: Sheets (grid, formulas, .xlsx/CSV).

### 2026-11-07 Writer v0.3: PDF export (File > Export as PDF..., src/fmt_pdf.c)
- DONE: A4 PDF with standard Helvetica fonts (not embedded; widths generated by tools/genpdfw.py -> src/pdfw.h), own line breaking and page breaks, left/center/right/justify, bold/italic/underline/strike, size, colour, highlight, bullet/numbered lists, indent. Integer-only (milli-point) maths, no compression.
- Verified on host (ASan/UBSan): 40-paragraph, 7-page test document opens in pypdf, text extracts correctly, poppler renders it (checked page 1 visually).
- NOT verified: the menu/file-dialog path inside QEMU/VirtualBox; Acrobat/Edge viewers; non-ASCII text (Writer is ASCII only); page numbers/headers not written; long docs create large uncompressed files.
- Next: unsaved-changes prompt, then Sheets.

### 2026-11-07 Writer v0.2: .docx import + export (src/fmt_docx.c)
- DONE: Save / Save As with a name ending `.DOCX` writes a real Word file (text, bold/italic/underline/strike, size, colour, highlight, alignment, indent, bullet + numbered lists, A4 page). Open detects any zip ("PK") and imports word/document.xml (+ numbering.xml): runs and styles, headings/Title as bold sizes, lists, alignment, indent, tables flattened to one paragraph per cell, smart quotes/dashes mapped to ASCII, other non-ASCII -> `?`.
- Fixed: Writer save failures were never shown (`fs_write_file` returns bool).
- Verified on host: 300 random documents export -> import roundtrip identical (text, styles, paragraph props) under ASan/UBSan; export opens in python-docx and converts to PDF in LibreOffice; docx made by python-docx imports correctly (heading, colour, italic, centered, bullet/number, table).
- NOT verified: the Writer Open/Save As GUI path with a .docx inside QEMU/VirtualBox (only the module was tested on host), docs with images/headers/footnotes (ignored), fonts other than ASCII, very large docx (>4 MB refused).
- Next: PDF export, unsaved-changes prompt.

### 2026-11-07 Week 2 start: Writer v0.1 (rich text engine + app)
- DONE: Writer font family (tools/genwfonts.py -> src/wfonts.bin via .incbin; Inter Regular/Bold/Italic/BoldItalic x 8 sizes 9-36 pt; ASCII only), `gfx_clip()` rectangle, rich text engine (`rich.h`, `ui_rich.c`: per-char style, per-paragraph align/list/indent, word wrap, justify, selection, caret, up/down with remembered column, Ctrl+arrows, undo/redo snapshots with typing merge, rich clipboard + plain text to other apps, find, native .FWD save/load). Writer app (`w_writer.c`, dock + launcher icon): menus File/Edit/Format, toolbar (B/I/U/S, size -/+, text colour and highlight palettes, align L/C/R/J, bullets, numbering, indent), page view with scroll, find bar, status bar (words/chars/line/col), Open/Save/Save As via the file dialog, export as text, double-click word / triple-click paragraph select, title shows `*` when modified.
- Verified: host ASan/UBSan fuzz of the engine (300k random edits/undo/redo/format/layout/save-load roundtrip, 0 errors); QEMU: typing, wrap, justify, italic, size +, colour popup, bullets (Enter continues list, Enter on empty bullet ends it), Save As dialog -> title/file, opening a plain .TXT file, 0 kernel exceptions.
- NOT done / NOT verified: .docx import/export, PDF export, images, tables, headers/footers, page breaks/real pagination, styles (Heading 1..), font family choice, line spacing, spell check, unsaved-changes prompt on close, mouse drag selection and drag past the edge, copy/paste between two Writers, large documents (>100 KB) performance, Devanagari/non-ASCII text (fonts are ASCII only), selection highlight on justified lines is drawn with unjustified widths (cosmetic), VirtualBox.
- Test harness note: my QEMU click tests are timing-sensitive (clicks sent before boot finished were lost once); not an OS bug.

### 2026-11-07 Week 1 part 5: file dialog (Open / Save As)
- DONE: `ui_filedlg(x,y,save,dir,deflt,owner,cb)` in ui_filedlg.c (folder list, folders first, ".." up, scrollbar, wheel/keys, double-click, name field in save mode, Open/Save + Cancel). New window flag `close_req` (wm closes the window after the poll loop, so a dialog can close itself safely) and `wm_alive()` (callback only runs if the owner window still exists). Notepad: File > Open... (Ctrl+O), Save (asks for a name if none, Ctrl+S), Save As..., title shows the file name, CRLF normalised on open.
- QEMU: dialog opens; keyboard selection; opened limine.conf from the root; Save with default NOTE.TXT then dialog reopened; 0 kernel exceptions.
- NOT verified: navigating into subfolders (path label shows "(subfolder)" when started inside a folder), saving into a subfolder, mouse clicks/double-click in the dialog, scrollbar drag in the dialog, name field editing (only default name used), overwriting an existing file, VirtualBox.
- Pruthvi's apps can use `ui_filedlg` now (see ui.h).

### 2026-11-06 First VirtualBox test by Pruthvi + ACPI shutdown fix
- VirtualBox result (Pruthvi): boots straight to the desktop; apps work; menu hover works; launcher problem seen (may have been the old VDI - needs recheck with the "41 apps" counter build); Music gives NO sound; Shutdown (power menu) FREEZES.
- FIX (not yet verified in VirtualBox): shutdown now reads the real ACPI tables (Limine RSDP -> RSDT/XSDT -> FADT PM1a/PM1b ports + DSDT `_S5_` sleep type) instead of guessing port 0x4004. Limine base revision 3 does not map ACPI memory in the HHDM, so tables are mapped with vmm_map_mmio (first attempt faulted at boot - found by QEMU test). QEMU: serial prints `acpi: pm1a=0x604 slp=0` and "shutdown confirm" exits QEMU. Old port guesses kept as fallback.
- NEW terminal command `audio` prints the detected sound card (AC97 / Intel HD Audio / none). QEMU without audio device prints "none".
- Sound in VirtualBox: cause unknown. To check: VM Settings > Audio enabled, host driver DirectSound, controller Intel HD Audio or ICH AC97; run `audio` in Friday's terminal and report the line. Driver bring-up on VirtualBox's AC97/HDA is UNTESTED.

### 2026-11-06 Merge of Pruthvi's 24 apps (branch pruthvi -> claude)
- DONE: merged friday-apps.zip (25 entries in u_apps.c incl. App Hub; Snake, Calculator, Units, 2048, Minesweeper, Tetris, Chess, Todo, Pomodoro, Sticky, World Clock, Flashcards, Logic Gates, K-Map, Algorithms, Hex Viewer, Plotter, Markdown, Spreadsheet, SysMon, Contacts, Piano, Pixel Art, Sound Lab). Build is warning-free. UAPP_MAX raised 24 -> 64 (25 apps overflowed the launcher list by one).
- QEMU: launcher shows 41 apps and scrolls (Down key); every app launched from the launcher and received a few keys (Down/Right/A/Enter/Esc): 0 kernel exceptions. NOT done: playing each app properly (games, chess moves, saving Todo/Sticky/Contacts), 3 windows at once, sound apps (Piano/Sound Lab) audio check, VirtualBox.
- Seen: Hex Viewer header row overlaps slightly (Pruthvi's file).

### 2026-11-06 Week 1 part 4: hover + launcher scroll
- DONE: `want_hover` window flag, wm delivers ev=0 moves without a button (Notepad menus now highlight on hover). Launcher grid: starts below the search bar, only visible rows drawn, scroll by mouse wheel / Up / Down / PgUp / PgDn, scroll bar, "N apps" counter, scroll resets on search/open/close. QEMU: layout checked with 17 apps; scrolling checked by forcing 2 visible rows (Down key moved the grid, scroll bar drawn), then reverted.
- NOT DONE yet: file picker dialog (ui_filedlg.c), Notepad Open/Save As. Not verified: mouse-wheel scrolling in the launcher (only the keyboard path was exercised), hover highlight screenshot, VirtualBox.
- Reported by Pruthvi: launcher showed no scroll/search with 36 apps (his IDE built an "App Hub" app as workaround). Fixed here in desk.c/wm.c (my files); his apps not merged yet (waiting for his bundle/patch).
### 2026-11-06 - Week 1 part 3: widgets (button, text field, menu bar, scrollbar) + Notepad v3
- Done: src/ui_widgets.c (+ ui.h): ui_button, ui_vscroll, ui_menubar, ui_field. Notepad now has File/Edit menus (New, Save, Undo, Redo, Cut, Copy, Paste, Select All, Find, Find Next), a Find bar (Ctrl+F, Enter = next, Esc closes, case-insensitive, wraps), a vertical scrollbar and a status bar (name, Ln/Col, char count).
- Tested (QEMU): File/Edit menus open, Cut chosen from the menu removed the text; Ctrl+F finds and highlights the 2nd word; scrollbar thumb appears with 40+ lines and dragging it to the top scrolls the text. No kernel exceptions.
- Not working / unverified: hovering a menu item does not highlight it in my test (hover without a pressed button may not reach the window - needs a look in wm.c); File > Save and New not exercised this round; no horizontal scrollbar; text field has no selection; widgets untested in VirtualBox.
### 2026-11-06 - Week 1 part 2: keyboard Ctrl/Shift, text edit engine, Notepad rebuilt on it
- Done: kbd.c tracks Ctrl/Shift (Ctrl+letter = KEY_CTRL|letter, queue widened to 16 bit); src/ui.h + ui_edit.c (buffer, caret, selection, clipboard, 200-step undo/redo, up/down column memory); Notepad rewritten on it: mouse drag + Shift+click/arrows selection, Ctrl+A/C/X/V/Z/Y/S. Terminal: Ctrl+C/Ctrl+D now work from the keyboard (they never did before; found while testing). Makefile now tracks header dependencies (-MMD).
- Tested (QEMU): type, Ctrl+A/C/V/V/Z, Shift+Left selection highlight; `cat` interrupted by Ctrl+C. Host ASan test of the engine passed.
- Bug found: Ctrl+V crashed the kernel (page fault) because the Makefile did not rebuild ui_edit.o after a header change (stale object saw clip_get as returning int). Fixed by dependency tracking.
- Not done: word-jump (Ctrl+arrows), double-click word select, find/replace, Notepad word wrap, text field / button / menu / scrollbar widgets (next), Ctrl combos for non-letters.
### 2026-11-06 - Version marked: tag v0.6-split, branches pruthvi / claude / main
- Baseline for independent work. Nothing functional changed.
### 2026-11-06 - Work split + user app registry
- Done: src/u_apps.c registry (+ launcher/search integration via ids 2000+ in desk.c, wm_launch_user in wm.c), src/u_example.c template app, disk/U copied to /U, DEV.md ownership + task split. QEMU-tested: Example launches from launcher search and counts clicks.
- Not done: user apps do not appear in the dock (launcher only); no shared widgets yet.
### 2026-11-05 - Week 1 part 1: zip + XML + clipboard store
- Done: src/inflate.c (raw DEFLATE, moved out of image.c; PNG still decodes - checked Adam7 PNG in Photos, QEMU), src/zip.c (reader with CRC check, writer with stored entries), src/xml.c (DOM, entities, CDATA, prefix-insensitive lookups), src/clip.c, src/office.h.
- Tested on host (gcc, not in kernel): real .docx/.xlsx/.pptx made by python-docx/openpyxl/python-pptx and a LibreOffice .odt all open, all parts CRC-OK, all XML parts parse; 300-paragraph docx text extracted; our zip writer output passes python zipfile testzip. Kernel build clean (no warnings). Parsers not yet run INSIDE the OS because no app calls them yet.
- Bug found+fixed by test: XML depth counter never decremented, so documents with >200 elements failed.
- Not done: zip write has no compression (files bigger), no zip64, no encrypted zips, XML has no DTD internal subset.
### 2026-11-05 - Collaboration setup
- Done: git repo (main), .gitignore, DEV.md (setup, how to add an app, ownership rules, patch workflow), friday.bundle. Fresh clone builds with make image (QEMU image only, not booted).
- Fixed: limine/ had its own .git (not included in clone) - removed so it is vendored.
### 2026-11-05 - Planning: 2-month scope
- Done: estimate (levels A-D), B-lite plan, then user made Office suite non-negotiable; plan rewritten in section 9. No code changed. Nothing new to verify.
### 2026-11-05 - TLS 1.3 + RSA-PSS
- Done: TLS 1.3 client (AES-128-GCM, x25519, HKDF schedule, CertificateVerify, Finished, KeyUpdate); RSA-PSS verify in TLS 1.2 and 1.3.
- Tested (QEMU vs host openssl s_server): TLS1.3+RSA, TLS1.3+P-256, TLS1.3+P-384 chain, TLS1.2+RSA-PSS: all downloaded a file.
- Not working / missing: ChaCha20-only servers, HelloRetryRequest, resumption, client certs. Not tested against real internet (sandbox cannot reach external hosts).
### 2026-11-05 - ECDSA P-384
- Done: generic P-256/P-384 ECDSA, SHA-384, sigalg 0x0503, group 0x0018 advertised.
- Problem found: first QEMU try failed "no shared cipher" because the P-384 group was not advertised; fixed. Test servers also die after one error (harness issue, not OS).
### 2026-11-05 - Intel HDA audio
- Done: controller reset, CORB/RIRB, codec path search, 48 kHz stream. Problem: QEMU stalled CORB when RINTCNT=0; fixed. Real Realtek codecs untested.
### 2026-11-05 - Terminal/Files resize, Adam7 PNG, Files search
- Done and QEMU-tested. Bug fixed: scroll became -1 when selection was -1 (blank row).
### 2026-11-04 - munmap/mremap/sendfile, speed pass 2, GUI v1, Packages app, sockets, cert verification, dynamic linking, Python
- Done and QEMU-tested. Problems fixed: 24 MB download alloc failure (now falls back to smaller), dock-zone made drag redraws full (margin tuned).
### Earlier
- Boot, kernel, FAT32, glass desktop, apps, e1000/TCP/HTTP/TLS1.2, Linux compat (fork/exec/signals/threads), see ROADMAP.md.

## Known issues / unverified
- NEVER verified in real VirtualBox or on real hardware (only QEMU/OVMF).
- Real internet HTTPS/DNS untested (sandbox has no external network).
- Only one TCP connection at a time.
- ash prints "can't access tty; job control turned off".
- Memory is eagerly allocated (large programs waste RAM).
