# AGENTS.md - instructions for the AI assistant in Pruthvi's IDE (Antigravity / Cursor / Copilot / any)
Read this file fully before writing code. Project: **Friday OS**, a 64-bit hobby operating system written from scratch (x86_64, UEFI, C + NASM). The human is Pruthvi (student). He works on branch `pruthvi`; another engineer (Claude) works on branch `claude`. Both must never edit the same files.

## 1. What you may edit (hard rule)
ALLOWED: `src/u_apps.c`, `src/u_*.c`, `src/u_*.h`, `disk/U/**`, and `DEV.md` notes if asked.
FORBIDDEN (ask Pruthvi to request it from Claude instead): every other file - kernel.c/h, wm.c, desk.c, gfx.c, apps.c, files.c, notepad.c, Makefile, linker/limine files, net/tls/pki, lsys.c, image.c, ui_*.c, fmt_*.c, w_*.c, zip/xml/inflate/clip, tools/, other disk/ folders.
If a task seems to need a forbidden file, STOP and write the needed change as a request (what API/bug, why) instead of editing.

## 2. Environment and build
- Freestanding C (gnu11), no libc, no malloc/printf/float. Kernel code is built with `-mgeneral-regs-only`: **NO float/double, no SSE, no division by zero (guard it) - use integers / fixed-point (e.g. value*256).**
- Use only what `src/kernel.h` declares: `kzalloc/kmalloc/kfree`, `memcpy/memset`, `kstrlen/kstrcmp/kstrncmp/kstrcpy_n`, `ksnprintf(buf,n,fmt,...)`, `ticks` (100 Hz counter), `rtc_get/rtc_date`, `fs_*` (FAT32 file API), `gfx_*`, `kbd`/`KEY_*`.
- Build+run: `make run` (needs WSL/Linux with: build-essential nasm qemu-system-x86 qemu-utils ovmf mtools dosfstools python3 python3-pil). It opens QEMU. Open your app via the launcher (grid icon, bottom-left of the dock), type its name, Enter.
- Compile warnings are errors in spirit: the tree builds with `-Wall -Wextra`; keep it warning-free.

## 3. How an app works (copy `src/u_example.c`)
An app is a `window_t` built by `window_t *app_xxx(int x, int y)`; allocate with `kzalloc`, fill callbacks, return it. Register it in `src/u_apps.c` (declare prototype, add `{ "Name", app_xxx }`). Nothing else.
- `draw(window_t *w, int cx, int cy)`: paint the content area; (cx,cy) = top-left of the content (below the title bar). Content size is `w->w` x `w->h - TITLE_H`. Called every redraw; keep it cheap (no allocation, no loops over thousands of items).
- `key(window_t *w, int ch)`: ASCII (8 backspace, 10 enter, 27 esc) or `KEY_UP/DOWN/LEFT/RIGHT/HOME/END/PGUP/PGDN/DEL` (0x7F, 0x80-0x87). Ctrl+letter = `KEY_CTRL | 'a'..'z'`; `kbd_shift_down()` / `kbd_ctrl_down()` give modifier state.
- Ready-made helpers: clipboard `clip_set/clip_get` (office.h), multi-line text editor engine `ued_*` (ui.h: caret, selection, undo, Ctrl+C/V). Read GETTING_STARTED.md for the workflow and debugging tips.
- `mouse(window_t *w, int lx, int ly, int buttons, int ev)`: lx/ly relative to the content; `ev` 0=move 1=press 2=release; buttons bit0 = left. Act on `ev == 1`.
- `wheel(w, dz)`, `destroy(w)` (free what YOU allocated in priv; `w->priv` itself and `w` are freed by the window manager), `poll(w)` (return true to request a redraw, for timers/animation).
- Games/animation: set `w->animate = true` and update state from `ticks` (not from frame count) so speed is the same on every PC.
- Resizable windows: set `w->resize = fn(w, cw, ch)`, `w->minw`, `w->minh`.
- State lives in a struct you allocate into `w->priv`. No global mutable state except `static` constants (several windows of the same app can be open).
- Drawing: `gfx_fill_rect, gfx_rrect, gfx_line, gfx_circle, gfx_text(&font_ui, x, y, str, 0x00RRGGBB)`; fonts `font_sm/ui/ub/med/big/huge`; colours as `0x00RRGGBB` (`COL_BLUE`, `COL_WIN` window bg, `COL_INK` text, ...). Theme: light "liquid glass" macOS look, rounded corners (r 8-12), COL_WIN backgrounds, COL_BLUE accents. Match it.
- Files (FAT32, see `fs_*` in kernel.h): find your folder with `fs_find(fs_root(), "U", &ent)`, list with `fs_list(dir, ...)`, read with `fs_read_file`, write with `fs_write_file(dir, "NOTES.MD", data, size)`. Keep file names short and uppercase. Put your data in `disk/U/` (appears as `/U` on the disk). Writes persist only in the running disk image.
- Sound: `beep(hz, ms)`; notifications: `notify(title, body)`.

## 4. Quality bar (do not skip)
1. Every app: no crash on any key/mouse input, no buffer overflow (use `ksnprintf` with sizes, bound all arrays), handles window resize/minimise, frees memory in `destroy`.
2. No dynamic allocation inside `draw`. Max one `kmalloc` pool per window created in the constructor.
3. Test in QEMU (`make run`) before saying "done": open it, use it, close it, open again, open 3 windows at once. Say honestly "tested in QEMU" - VirtualBox/real PC is not verified unless Pruthvi tested it.
4. One commit per app: `git add -A && git commit -m "calc: scientific mode"`. Then send Claude: `git format-patch v0.6-split` (or zip of the allowed files).

## 5. Task list and order (Pruthvi's side)
Do them in this order; each has acceptance criteria. Finish one, commit, then the next.
1. **Snake** (u_snake.c): grid 24x16, arrow keys, score, game over + restart on Enter, speed increases every 5 foods. Uses `animate` + `ticks`.
2. **Scientific calculator** (u_calc.c): buttons clickable + keyboard; + - * / %, parentheses, sqrt, powers, memory M+/M-/MR; display history line; **fixed-point or integer-only math (no float)** - implement decimals as scaled integers or a small decimal type; Programmer mode (HEX/DEC/OCT/BIN, AND/OR/XOR/NOT/shifts, 64-bit).
3. **Unit converter** (u_units.c): length, mass, temperature, speed, data (KB/MB/GB), two text fields + dropdown-like selectors.
4. **2048**, **Minesweeper**, **Tetris** (u_2048.c, u_mines.c, u_tetris.c), then **Chess** (legal moves, check, simple AI depth 2 using integers).
5. **Todo/timetable** (persist to `/U/TODO.TXT`), **Pomodoro** (25/5 timer with `beep`), **Sticky notes** (persist), **World clock/calendar** (use `rtc_get/rtc_date`).
6. **Flashcards/quiz** (cards from `/U/CARDS.TXT`, `question|answer` per line).
7. **Logic gate simulator** (AND/OR/NOT/XOR/NAND, drag gates, wires, truth table), **K-map solver**, **algorithm visualizer** (bubble/quick/merge sort bars, BFS/DFS on a grid), **hex viewer** (open any file from the disk), **function plotter** (integer/fixed-point sampling).
8. **Markdown notes** (edit + preview, files in `/U/NOTES/`).
When Claude announces the UI toolkit (ui_*.h: buttons, text boxes, menus, scrollbars), move apps to it.

## 6. How to answer Pruthvi
He writes Hinglish (Hindi in Roman letters + English). Reply in the same style, short, step by step. Before coding, state in 2-3 lines what you will build and which file. After coding, give the exact commands to build and test. Never claim something works unless it was run.
