# Working on Friday OS together (Pruthvi + Claude)

## Setup (WSL / Ubuntu)
    sudo apt install build-essential nasm qemu-system-x86 qemu-utils ovmf mtools dosfstools python3 python3-pil git
    git clone friday.bundle friday      # or: tar xzf friday-src.tar.gz
    cd friday && make run               # QEMU window, serial log in the terminal
    make vdi                            # build/friday.vdi for VirtualBox (see README.md)

## How to add a new app (window)
1. New file src/myapp.c, write `window_t *app_myapp(int x, int y)` (copy src/breakout.c as a template: draw/key/mouse callbacks).
2. src/kernel.h: add `APP_MYAPP` to the enum before NAPPS and declare `app_myapp`.
3. src/wm.c: add the name to `app_names[]` and a branch in the launch switch (`else if (app == APP_MYAPP) w = app_myapp(x, y);`).
4. src/desk.c: add it to the launcher order (`lc_order`) and optionally the dock.
5. The Makefile picks up every src/*.c automatically.

## Rules so we do not break each other's work
- Branches: `main` is what builds and boots. Work on a branch per feature (`git checkout -b office-writer`), merge only when `make run` boots.
- Ownership to avoid merge conflicts: Claude = kernel, drivers, net, TLS, Linux compat, UI toolkit + Office file formats (zip/xml/docx/xlsx/pptx). Pruthvi = new apps' screens/features (student apps, games, Writer/Sheets/Slides UI polish), icons, wallpapers, docs. Touching the same file? Say so in chat first.
- Send changes back as one of: (a) `git bundle create mine.bundle main..HEAD` or `git format-patch main`, or (b) the changed files zipped. Claude applies them, builds, tests and sends back a new tar + vdi.
- Every task: update CHECKLIST.md (done / not working / unverified) and commit with a clear message.
- Test only counts if it ran: say "QEMU" or "VirtualBox" or "real PC" in the changelog.

## WHO OWNS WHICH FILES (so we never edit the same file)  [updated 2026-11-06]
PRUTHVI owns (only he edits; Claude never touches):
- src/u_apps.c        the app registry: ONE line per app (see the comment at the top), this is the only shared "glue" he edits
- src/u_*.c, src/u_*.h  every new app he writes (u_calc.c, u_snake.c, ...). Copy src/u_example.c to start.
- disk/U/**           data files for his apps (copied to /U on the disk image automatically)
CLAUDE owns (Pruthvi does not edit; ask in chat instead):
- everything else: kernel.c/h, wm.c, desk.c, gfx.c, apps.c, files.c, notepad.c, net/tls/pki, lsys.c, image.c, Makefile, tools/, disk/ except disk/U
- src/ui_*.c (toolkit), src/fmt_*.c (docx/xlsx/pptx/pdf), src/w_writer.c, src/w_sheets.c, src/w_slides.c (Office apps), zip/xml/inflate/clip
If you need something from Claude's side (a new toolkit widget, a kernel API, a bug), write it in chat; Claude adds it. If he needs a change in a Claude file urgently, send it as a patch and Claude applies it.

## Task split
PRUTHVI (standalone apps, only uses gfx_* and the window_t callbacks): Tier-1/2 apps below
- Scientific + programmer calculator (hex/bin/oct), unit converter
- Games: Snake, Tetris, Minesweeper, 2048, Chess
- Flashcards/quiz, Todo/timetable/calendar, Pomodoro, sticky notes, world clock
- Logic gate/circuit simulator + truth table/K-map, algorithm visualizer, hex viewer
- Plot/graph tool, Markdown notes (reads/writes /U/NOTES/*.MD)
CLAUDE: UI toolkit, Writer, Sheets, Slides + formats, code editor + Run, PDF viewer, terminal tabs, process monitor, browser (JS/CSS), kernel/drivers/network/Linux compat, installer.
After the toolkit lands (Claude announces it), Pruthvi can switch his apps to the shared widgets (buttons, text boxes, menus).

## How he builds and tests his app
    make run                      # opens QEMU with the OS; click the launcher (top-left grid icon), search your app name, Enter
    git add -A && git commit -m "calc: first version"
    git format-patch main~N       # N = number of commits to send; or send src/u_*.c + src/u_apps.c as a zip

## Versions and branches (marked 2026-11-06)
- Tag `v0.6-split` = the common starting point of both of us. Everything before it is shared history.
- Branch `pruthvi` = Pruthvi's work (starts at v0.6-split). Branch `claude` = Claude's work (starts at v0.6-split). `main` = the merged, booting version.
- Start: `git checkout pruthvi` (after `git clone -b main friday.bundle friday && cd friday && git fetch origin '+refs/heads/*:refs/heads/*'` or just `git checkout -b pruthvi v0.6-split`).
- Merge: Claude merges `pruthvi` into `main` when `make run` boots; because file ownership is disjoint (only src/u_apps.c is touched by Pruthvi among shared files) conflicts should not happen.
- See what changed since the split: `git diff v0.6-split --stat`.
