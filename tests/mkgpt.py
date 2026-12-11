#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# mkgpt.py - wrap a FAT image in a GPT (protective MBR + EFI PART), the other way a
# real stick presents its volume, for fat_ro's fat_find_boot_ex tests.
#
#   tests/mkgpt.py SRC_FAT_IMG OUT_IMG [PART_LBA]     default PART_LBA = 34
#
# Layout (what sgdisk would make, minus the backup GPT at the end, which our reader
# never looks at):
#   LBA 0        protective MBR: 55 AA, one entry, type 0xEE, start LBA 1
#   LBA 1        GPT header: "EFI PART", 92 bytes, entries at LBA 2, 128 entries of 128 B
#   LBA 2..33    the partition entry array: entry 0 = Microsoft basic-data GUID,
#                first LBA = PART_LBA, last LBA = end of the image; the rest empty
#   LBA PART_LBA the FAT volume, byte-identical to SRC_FAT_IMG
#
# Pure python on purpose: no sgdisk dependency, and the tests assert the exact LBA.
import struct
import sys
import zlib

PART_DEFAULT = 34
MS_BASIC_DATA_GUID = bytes.fromhex("a2a0d0ebe5b9334487c068b6b72699c7")  # EBD0A0A2-B9E5-4433-87C0-68B6B72699C7 LE


def main():
    if len(sys.argv) < 3:
        sys.exit(f"usage: {sys.argv[0]} SRC_FAT_IMG OUT_IMG [PART_LBA]")
    src, out = sys.argv[1], sys.argv[2]
    part = int(sys.argv[3]) if len(sys.argv) > 3 else PART_DEFAULT

    f32 = open(src, "rb").read()
    assert len(f32) % 512 == 0, "the FAT image must be whole sectors"
    sectors = len(f32) // 512
    total = part + sectors
    img = bytearray(total * 512)

    # LBA 0: protective MBR
    img[0x1BE + 4] = 0xEE                                   # type: GPT protective
    img[0x1BE + 8:0x1BE + 12] = struct.pack("<I", 1)        # start LBA 1
    img[0x1BE + 12:0x1BE + 16] = struct.pack("<I", total - 1)
    img[510:512] = b"\x55\xaa"

    # LBA 1: GPT header (92 bytes), CRC over the header with the CRC field zeroed
    hdr = bytearray(92)
    hdr[0:8] = b"EFI PART"
    hdr[8:12] = struct.pack("<I", 0x00010000)               # revision 1.0
    hdr[12:16] = struct.pack("<I", 92)                      # header size
    hdr[24:32] = struct.pack("<Q", 1)                       # this header's LBA
    hdr[32:40] = struct.pack("<Q", total - 1)               # backup header's LBA
    hdr[40:48] = struct.pack("<Q", part)                    # first usable LBA
    hdr[48:56] = struct.pack("<Q", total - 1)               # last usable LBA
    hdr[56:72] = bytes(range(16))                           # disk GUID (arbitrary)
    hdr[72:80] = struct.pack("<Q", 2)                       # partition entries at LBA 2
    hdr[80:84] = struct.pack("<I", 128)                     # 128 entries
    hdr[84:88] = struct.pack("<I", 128)                     # 128 bytes each
    hdr[16:20] = struct.pack("<I", zlib.crc32(bytes(hdr)) & 0xFFFFFFFF)
    img[512:512 + 92] = hdr

    # LBA 2: entry 0 = Microsoft basic data, [part, total-1]
    ent = bytearray(128)
    ent[0:16] = MS_BASIC_DATA_GUID
    ent[32:40] = struct.pack("<Q", part)
    ent[40:48] = struct.pack("<Q", total - 1)
    ent[56:72] = "STICK".encode("utf-16-le")               # partition name
    img[2 * 512:2 * 512 + 128] = ent

    # the volume, untouched
    img[part * 512:total * 512] = f32

    open(out, "wb").write(img)
    print(f"mkgpt: {out}: {total} sectors, GPT with one basic-data partition at LBA {part} "
          f"wrapping {src} ({sectors} sectors)")


if __name__ == "__main__":
    main()
