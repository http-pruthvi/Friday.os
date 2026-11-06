# Operating System Architecture

## Kernel Subsystems
- **Memory**: Physical Frame Allocator & VMM (4-level paging)
- **Scheduler**: Preemptive Round-Robin timer interrupts
- **GUI Engine**: Liquid glass compositor with dirty rectangles
- **Filesystem**: FAT32 driver with LFN support

### Status
- [x] Bootloader handover via Limine UEFI
- [x] Core graphical desktop
- [x] User application suite
