#!/usr/bin/env python3
"""Write a protective MBR + GPT with one EFI System Partition into a raw disk image.
usage: mkgpt.py IMAGE PART_START_LBA PART_SECTORS"""
import sys, struct, zlib, uuid, os

img, start, size = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
total = os.path.getsize(img) // 512
last = total - 1
ESP = uuid.UUID("C12A7328-F81F-11D2-BA4B-00A0C93EC93B").bytes_le
disk_guid = uuid.uuid4().bytes_le
part_guid = uuid.uuid4().bytes_le

entry = bytearray(128)
entry[0:16] = ESP
entry[16:32] = part_guid
struct.pack_into("<QQQ", entry, 32, start, start + size - 1, 0)
entry[56:128] = "Friday OS".encode("utf-16le").ljust(72, b"\0")   # exactly 72 bytes: keeps the entry 128 bytes
assert len(entry) == 128
entries = bytes(entry) + bytes(128 * 127)
entries_crc = zlib.crc32(entries) & 0xFFFFFFFF

def header(cur, backup, entries_lba):
    h = bytearray(92)
    h[0:8] = b"EFI PART"
    struct.pack_into("<IIIIQQQQ", h, 8, 0x00010000, 92, 0, 0, cur, backup, 34, last - 33)
    h[56:72] = disk_guid
    struct.pack_into("<QIII", h, 72, entries_lba, 128, 128, entries_crc)
    struct.pack_into("<I", h, 16, zlib.crc32(bytes(h)) & 0xFFFFFFFF)
    return bytes(h).ljust(512, b"\0")

mbr = bytearray(512)
struct.pack_into("<B3sB3sII", mbr, 446, 0, b"\x00\x02\x00", 0xEE, b"\xff\xff\xff", 1, min(last, 0xFFFFFFFF))
mbr[510:512] = b"\x55\xaa"

with open(img, "r+b") as f:
    f.seek(0);          f.write(mbr)
    f.seek(512);        f.write(header(1, last, 2))
    f.seek(1024);       f.write(entries)
    f.seek((last - 32) * 512); f.write(entries)
    f.seek(last * 512); f.write(header(last, 1, last - 32))
print(f"GPT written: ESP at LBA {start}, {size} sectors")
