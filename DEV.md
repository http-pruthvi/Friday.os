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
