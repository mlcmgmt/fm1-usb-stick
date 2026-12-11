#!/bin/sh
# SPDX-License-Identifier: MIT
# mkimage.sh - the FAT images the tests read, made by dosfstools + mtools (not by anything shaped to fit this reader).
#   tests/mkimage.sh [OUTDIR]     default tests/images
# Byte i of each file is (i*7 + (i>>8)) & 0xFF, which the tests recompute.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=${1:-$HERE/images}
mkdir -p "$OUT"

python3 - "$OUT" <<'PY'
import sys
for name, n in (("long.bin", 70000), ("short.bin", 1000), ("big.bin", 600000)):
    open(sys.argv[1] + "/" + name, "wb").write(bytes((i * 7 + (i >> 8)) & 0xFF for i in range(n)))
PY

# make IMAGE SIZE_MiB LABEL [mkfs options]
make() {
    img="$OUT/$1"; mib=$2; label=$3; shift 3
    dd if=/dev/zero of="$img" bs=1M count="$mib" status=none
    mkfs.vfat "$@" -n "$label" "$img" >/dev/null
    mmd -i "$img" ::/TRACKS
    mcopy -i "$img" "$OUT/long.bin" "::/TRACKS/Track One 130bpm.wav"
    mcopy -i "$img" "$OUT/short.bin" "::/TRACKS/TRACK002.WAV"
}
make f16.img 16 STICK16 -F 16
make f32.img 64 STICK32 -F 32

# for test_hint: one larger file on small clusters
make hint.img 64 STICK32 -F 32 -s 1
mcopy -i "$OUT/hint.img" "$OUT/big.bin" "::/TRACKS/Big.bin"

# f32.img behind an MBR partition table (at LBA 2048), as most sticks are
python3 - "$OUT" <<'PY'
import struct, sys
out = sys.argv[1]
part = 2048
vol = open(out + "/f32.img", "rb").read()
sectors = len(vol) // 512
img = bytearray((part + sectors) * 512)
img[0x1BE:0x1BE + 16] = bytes([0, 0, 2, 0, 0x0C, 0xFF, 0xFF, 0xFF]) + struct.pack("<II", part, sectors)
img[510:512] = b"\x55\xaa"
img[part * 512:] = vol
open(out + "/f32mbr.img", "wb").write(img)
PY
python3 "$HERE/mkgpt.py" "$OUT/f32.img" "$OUT/f32gpt.img" 34 >/dev/null
