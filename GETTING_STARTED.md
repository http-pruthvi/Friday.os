# Friday OS - Getting started for Pruthvi (read once, keep open)
Updated 2026-11-06. Everything below was checked against the current source.

## 1. One-time setup (WSL Ubuntu on Windows, or any Linux)
    sudo apt update
    sudo apt install -y build-essential nasm qemu-system-x86 qemu-utils ovmf mtools dosfstools python3 python3-pil git
    tar xzf friday-src.tar.gz            # gives the folder `friday` (already a git repo, branch `pruthvi`)
    cd friday
    make run                             # builds everything and opens QEMU
If `make run` opens a window with the Friday desktop, setup is fine. First build takes about a minute.
VirtualBox: `make vdi` makes build/friday.vdi (UEFI must be ON, controller SATA, NIC "Intel PRO/1000 MT Desktop").

## 2. Your daily loop (this is the whole workflow)
1. Write/edit ONLY your files: `src/u_*.c`, `src/u_apps.c`, `disk/U/*` (see AGENTS.md).
2. `make run` -> click the launcher (grid icon in the dock) -> type your app name -> Enter.
3. Something wrong? Look at the terminal where you ran `make run`: kernel messages and crashes print there.
4. Works? `git add -A && git commit -m "snake: first version"`.
5. Send me: `git format-patch -1` (creates a .patch file) or zip of your changed files. I merge, build and send back a new zip.

## 3. How to approach ANY app (the method)
1. Write the goal in 3 lines (what it shows, what keys/mouse do, how you win/lose/save).
2. Split the state from the drawing: one `struct` holds ALL the state (board, score, timer). `draw()` only reads the struct and paints. Key/mouse handlers only change the struct. If something looks wrong, the bug is either in state logic or in drawing, never both - you can print the state to the serial log to check.
3. Build in steps and run after each step: (a) empty window opens, (b) draw a static picture, (c) react to one key, (d) full logic, (e) game over / edge cases, (f) polish. Never write 300 lines before the first run.
4. Test the dumb cases: hold a key, click everywhere, resize/minimise, open 3 windows, close and reopen.
5. Use integers only: no `float`/`double` in the kernel. Fixed point: store 3.25 as 325 with scale 100, or value*256.

## 4. Code you need (all from src/kernel.h, src/ui.h, src/office.h)
A minimal app = copy `src/u_example.c`. Key facts:

    window_t *app_snake(int x, int y) {                // called when the user opens the app
        window_t *w = kzalloc(sizeof *w);              // always zero-allocate
        snake_t  *s = kzalloc(sizeof *s);              // your state struct
        if (!w || !s) { kfree(w); kfree(s); return NULL; }
        w->x = x; w->y = y; w->w = 400; w->h = 300 + TITLE_H;
        kstrcpy_n(w->title, "Snake", sizeof w->title);
        w->draw = snake_draw; w->key = snake_key; w->mouse = snake_mouse;
        w->animate = true;                             // redraw every frame (games)
        w->priv = s;
        return w;
    }
    static void snake_draw(window_t *w, int cx, int cy) {   // cx,cy = top-left of content
        snake_t *s = w->priv;
        gfx_fill_rect(cx, cy, w->w, w->h - TITLE_H, COL_WIN);
        gfx_text(&font_ui, cx + 10, cy + 10, "Score: 5", COL_INK);
    }

Drawing: `gfx_fill_rect(x,y,w,h,col)`, `gfx_rrect(x,y,w,h,radius,col,alpha)`, `gfx_line`, `gfx_circle`, `gfx_text(&font, x, y, str, col)`, `gfx_text_w(&font,str)` for width. Colours are 0x00RRGGBB.
Text numbers: `char b[32]; ksnprintf(b, sizeof b, "Score: %d", s->score);`
Time: `ticks` increases 100 times per second. Move the snake when `ticks - s->last >= 15` (150 ms), not every frame.
Random numbers: write a tiny generator in your struct: `s->seed = s->seed * 1103515245 + 12345; r = (s->seed >> 16) & 0x7FFF;` and seed it from `ticks`.
Keys (`key(window_t*, int ch)`): letters/digits as ASCII, 8 backspace, 10 Enter, 27 Esc, KEY_UP/DOWN/LEFT/RIGHT/HOME/END/PGUP/PGDN/DEL. Ctrl+letter arrives as `KEY_CTRL | 'a'`. `kbd_shift_down()` tells if Shift is held.
Mouse (`mouse(w, lx, ly, buttons, ev)`): lx/ly are relative to the content area; `ev` 0 move, 1 press, 2 release; `buttons & 1` = left button.
Clipboard: `clip_set(text, len)`, `const char *t = clip_get(&len)`.
Text editing for free: `ued_t` in ui.h (caret, selection, undo, Ctrl+C/V). `ued_key(e, ch, rows)` from your key handler, then draw `e->buf`.
Memory: `kzalloc/kmalloc/kfree`. Allocate once in the constructor; free in `destroy()` what you allocated INSIDE your state (not `w`, not `w->priv`).
Files: see `fs_*` in kernel.h; your data folder is `disk/U/` (shows up as /U). Reading a text file = `fs_find` + `fs_read_file`.
Sound: `beep(hz, ms)`. Pop-up: `notify("Title", "text")`.

## 5. Rules of C in this kernel (the traps)
- No libc: use `kstrlen kstrcmp kstrncmp kstrcpy_n ksnprintf memcpy memset memmove`. No `printf`, `malloc`, `float`, `double`, `<stdio.h>`.
- Arrays are not bounds-checked: a write past the end silently corrupts something else and crashes later somewhere unrelated. Always check indexes (`if (x < 0 || x >= W) return;`).
- Division/modulo by zero crashes the whole OS. Guard it.
- Do not use recursion deeper than ~100 levels (kernel stack is small) and no big arrays on the stack (> 2 KB): put big data in your `kzalloc`'d struct.
- Never allocate or loop for thousands of iterations inside `draw()`.
- `static` variables are shared by ALL windows of your app; keep state in the struct instead.
- `int` is 32 bit. Use `uint64_t`/`int64_t` for big math (calculator programmer mode) and print with `%d` after casting or split high/low halves.

## 6. If something goes wrong
| Symptom | What to do |
|---|---|
| Screen goes solid red | Kernel crash. The terminal shows `KERNEL EXCEPTION n rip=0x...`. Run `addr2line -f -i -e build/kernel.elf 0x<rip>` to see the file and line. |
| Build error | Read the FIRST error only; fix it, rebuild. |
| App not in launcher | Did you add the line in `src/u_apps.c` and the prototype above it? |
| Window opens but is blank | `draw` not set, or you draw outside `cx,cy,w->w,w->h-TITLE_H`. |
| Works once, crashes on second open | You used a `static` variable for state, or forgot `kzalloc`. |
| Random crashes later | An array write past its end. Add bounds checks. |
Debug print: `serial_puts("x=")` style output appears in the terminal where `make run` runs (see kernel.h for the serial helpers).

## 7. Asking your IDE's AI (copy these prompts)
- "Read AGENTS.md and GETTING_STARTED.md in this repo. Then build Task 1 (Snake) in src/u_snake.c and register it in src/u_apps.c. Only edit allowed files. First tell me the plan in 3 lines."
- After it writes code: "Review this for out-of-bounds array access, division by zero, float usage, and memory leaks in destroy()."
- If a build fails: paste the first error and say "fix only this error, do not rewrite the file".
Never accept a change that touches a file outside the allowed list.

## 8. What I (Claude) am doing meanwhile
UI toolkit (buttons, text fields, menus, scrollbars), then Writer, Sheets, Slides and file formats, code editor, PDF viewer. When a toolkit piece is ready I tell you; until then use plain `gfx_*` calls.
