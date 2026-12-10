"""Write a .t42 test file (42-byte WST packets: MRAG + 40 bytes) with our own pages,
for a channel's beige-teletext key (see src/video/vid_vbi.c). Usage: python mkt42.py out.t42
Each page is followed by 60 filler packets of magazine 8, row 30 (broadcast service data,
which page decoders ignore), as a broadcast spreads its pages: a page stays complete in a
decoder for most of the loop, between its header and its next one."""
import sys
H = [0x15,0x02,0x49,0x5E,0x64,0x73,0x38,0x2F,0xD0,0xC7,0x8C,0x9B,0xA1,0xB6,0xFD,0xEA]
def par(c):
    c &= 0x7f
    return c | (0 if bin(c).count("1") & 1 else 0x80)
def mrag(mag, row):
    return bytes([H[(mag & 7) | ((row & 1) << 3)], H[row >> 1]])
def text(s, n=40):
    s = s[:n].ljust(n)
    return bytes(par(ord(c)) for c in s)
def header(mag, page, title):
    b = bytes([H[page & 15], H[page >> 4], H[0], H[8], H[0], H[0], H[0], H[1]])  # C4 erase, C11 serial
    return mrag(mag, 0) + b + text(title, 32)
def row(mag, r, s):
    return mrag(mag, r) + text(s)
pages = {
    (1, 0x00): ["\x0d\x03 RECORDED T42 FILE", "", "\x07This page came from a .t42 file", "\x07named on the channel with", "\x06 beige-teletext=\"test.t42\"", "", "\x02 150 \x07Second recorded page"],
    (1, 0x50): ["\x0d\x06 PAGE 150 FROM T42", "", "\x03Looped packets, magazine 1", "\x05ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789"],
}
FILLER = mrag(8, 30) + bytes([H[0]]) + text("", 39)
out = bytearray()
for (mag, pg), rows in pages.items():
    out += header(mag, pg, "T42 FILE   %d%02X  Beige test" % (mag, pg))
    for i, s in enumerate(rows):
        out += row(mag, i + 1, s)
    out += FILLER * 60
assert len(out) % 42 == 0
open(sys.argv[1], "wb").write(out)
print(len(out) // 42, "packets")
