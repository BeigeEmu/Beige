#!/usr/bin/env python3
"""Make the Gigabyte GA-6GXU "2 GB patch" BIOS images (roms/machines/6gxu/6gxu_2gb.*).

Every GA-6GXU BIOS (1.0, 1.1, 1.2, F1c) compares the memory test's start with the top of
memory, both in 64 KB units, with a signed jump (CMP DX,BX / JGE at E000:2473-25D7 of the
main module). With exactly 2048 MB the top is 8000h, negative as a signed word, so the BIOS
skips the memory test, leaves its POST variables at 0000:0F50 empty and prints the rest of
POST from the top of the screen. This changes the JGE (0F 8D) into JAE (0F 83).

The main module (original.tmp, at 20000h) is decompressed, patched and recompressed (-lh5-,
lh5.py); its header (sizes, CRC-16, header sum) and the checksum byte after it (8-bit sum of
header and data, checked by the boot block) are rewritten. The DualBIOS code (awardext.rom)
checks the backup chip -- the same flash in Beige -- by a 16-bit word sum of 00000h-37FFFh
plus 3C000h-3FFFFh, so one free word of the padding after the module is set to keep that sum
as it was (0 on the DualBIOS versions); otherwise POST warns "BACKUP BIOS CHECKSUM ERROR!".

Usage: 6gxu-2gb.py <dir with 6gxu.10/.11/.12/.f1c> <output dir>
"""
import hashlib
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import award  # noqa: E402

PATTERN = re.compile(re.escape(bytes.fromhex('3bd30f8d')) + b'..' +
                     re.escape(bytes.fromhex('89965201899e5401')), re.S)
WORD_SUM_RANGES = [(0x00000, 0x38000), (0x3C000, 0x40000)]
EXPECTED_MD5 = {
    '10':  '369a001ee9df46de938ea75704cb749d',
    '11':  'b564792a38e8757495f87d22bc1840ce',
    '12':  'ae67070d96f9e04f1f272d05d05ed365',
    'f1c': 'f84b2db7a137667d3ef4f91b5d0af95f',
}


def word_sum(img):
    s = 0
    for lo, hi in WORD_SUM_RANGES:
        for k in range(lo, hi, 2):
            s += img[k] | (img[k + 1] << 8)
    return s & 0xFFFF


def patch(img):
    mod = [m for m in award.modules(img) if m['off'] == 0x20000][0]
    data = bytearray(award.extract(img, mod))
    hits = [m.start() for m in PATTERN.finditer(data)]
    if len(hits) != 1:
        raise ValueError("signed compare not found exactly once (%d)" % len(hits))
    data[hits[0] + 3] = 0x83
    limit = mod['end'] + 2
    while img[limit] == 0xFF:
        limit += 1
    new, _ = award.replace(img, mod, bytes(data), limit)
    new = bytearray(new)
    w = (limit - 2) & ~1
    if new[w] != 0xFF or new[w + 1] != 0xFF:
        raise ValueError("no free word for the sum fix-up")
    v = (0xFFFF + word_sum(img) - word_sum(new)) & 0xFFFF
    new[w], new[w + 1] = v & 0xFF, v >> 8
    assert word_sum(new) == word_sum(img)
    return bytes(new), hits[0]


def main():
    src, dst = sys.argv[1], sys.argv[2]
    for ext, md5 in EXPECTED_MD5.items():
        img = open(os.path.join(src, '6gxu.' + ext), 'rb').read()
        new, at = patch(img)
        out = os.path.join(dst, '6gxu_2gb.' + ext)
        open(out, 'wb').write(new)
        got = hashlib.md5(new).hexdigest()
        print('%s: patched at E000:%04X, MD5 %s%s' % (out, at, got, '' if got == md5 else ' (differs from the published image)'))


if __name__ == '__main__':
    main()
