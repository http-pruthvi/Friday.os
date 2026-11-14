# Friday OS tests

`make test` (or `python3 tests/run_tests.py [--verbose] [--keep] [name ...]`) boots `build/friday.img` headless in QEMU,
types commands into the Terminal through the QEMU monitor, mirrors the Terminal output to the serial port
(`serial on`) and checks it. Needs `qemu-system-x86_64`, OVMF and `mtools`.

| Test | What it checks |
|---|---|
| selftest | kernel self-test (`selftest` command, src/selftest.c): string/printf helpers, page allocator, heap, timer, RTC, FAT32 create/read/long names/multi-cluster/delete, block cache, scheduler API |
| memlx | 20 x 64 MB mmap/munmap, mremap, sendfile |
| cowlx | fork with 32 MB, copy-on-write correctness, 20 forks in a row |
| dpglx | demand paging: 300 MB lazy mmap, read() into untouched page, deep stack, malloc, munmap hole, fork |
| thrlx | threads + futex |
| python / lua | the big interpreters run and print the expected values |
| job control | `sleep 2 &` finishes with a Done notice |

The Linux test programs are in `tests/linux/*.c` (build: `gcc -O1 -static -o cowlx cowlx.c`; the binaries are checked in under
`disk/BIN`). Add a case by appending to `CASES` in `run_tests.py`. Everything runs in QEMU only: this does not replace a
VirtualBox / real-PC pass.

Server sockets: `python3 -m http.server 8080 &` is also started and queried from the host. `srvlx` (tests/linux/srvlx.c) listens on port 8080 inside the VM; the test forwards a free host port to it
(`hostfwd`) and fetches `/`, `/big` (100 KB, content checked) and one more page from the host.
