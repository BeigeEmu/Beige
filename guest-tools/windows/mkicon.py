#!/usr/bin/env python3
"""Make gtagent.ico: the Beige icon as classic BMP icon images (4, 8 and
32 bits per pixel), which Windows 95 and NT 4.0 can read -- the emulator's
own .ico files hold PNG images only.

    mkicon.py <Beige .ico with PNG images> <out .ico> [--win16 | --os2]

--win16: one 32x32 16-colour image, all Windows 3.x reads.
--os2: OS/2's own icon format, 32x32 and 40x40 in 256 and 16 colours.
"""
import io
import struct
import sys

from PIL import Image

VGA16 = [
    (0, 0, 0), (128, 0, 0), (0, 128, 0), (128, 128, 0),
    (0, 0, 128), (128, 0, 128), (0, 128, 128), (192, 192, 192),
    (128, 128, 128), (255, 0, 0), (0, 255, 0), (255, 255, 0),
    (0, 0, 255), (255, 0, 255), (0, 255, 255), (255, 255, 255),
]


def source_images(path):
    data = open(path, 'rb').read()
    count = struct.unpack_from('<HHH', data)[2]
    images = {}
    for i in range(count):
        w, h, _, _, _, _, size, off = struct.unpack_from('<BBBBHHII', data, 6 + 16 * i)
        img = Image.open(io.BytesIO(data[off:off + size])).convert('RGBA')
        images[img.width] = img
    return images


def row_bytes(bits):
    return ((bits + 31) // 32) * 4


def and_mask(img):
    w, h = img.size
    stride = row_bytes(w)
    out = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray(stride)
        for x in range(w):
            if img.getpixel((x, y))[3] < 128:
                row[x // 8] |= 0x80 >> (x % 8)
        out += row
    return bytes(out)


def bmp_image(img, bpp):
    w, h = img.size
    header = struct.pack('<IiiHHIIiiII', 40, w, h * 2, 1, bpp, 0, 0, 0, 0, 0, 0)
    if bpp == 32:
        pixels = bytearray()
        for y in range(h - 1, -1, -1):
            for x in range(w):
                r, g, b, a = img.getpixel((x, y))
                pixels += bytes((b, g, r, a) if a else (0, 0, 0, 0))
        return header + bytes(pixels) + and_mask(img)

    if bpp == 4:
        palette = VGA16
    else:
        palette = None
    rgb = Image.new('RGB', img.size, (0, 0, 0))
    rgb.paste(img, mask=img.split()[3])
    if palette is not None:
        pal_img = Image.new('P', (1, 1))
        flat = [c for rgb_ in palette for c in rgb_]
        pal_img.putpalette(flat + [0] * (768 - len(flat)))
        q = rgb.quantize(palette=pal_img, dither=Image.Dither.NONE)
    else:
        q = rgb.quantize(colors=256, dither=Image.Dither.NONE)
        flat = q.getpalette()[:768]
        flat += [0] * (768 - len(flat))
        palette = [tuple(flat[i:i + 3]) for i in range(0, 768, 3)]
    ncolors = 1 << bpp
    pal = b''.join(struct.pack('BBBB', b, g, r, 0) for (r, g, b) in palette[:ncolors])
    pal += b'\0' * (4 * ncolors - len(pal))
    stride = row_bytes(w * bpp)
    pixels = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray(stride)
        for x in range(w):
            idx = q.getpixel((x, y)) if img.getpixel((x, y))[3] >= 128 else 0
            if bpp == 8:
                row[x] = idx
            else:
                row[x // 2] |= (idx & 15) << (4 if x % 2 == 0 else 0)
        pixels += row
    return header + pal + bytes(pixels) + and_mask(img)


def os2_icon(images):
    """A bitmap array of colour icons ('BA' of 'CI') with OS/2 1.x headers."""
    head = b''
    bits = b''
    head_size = sum(14 + 2 * 26 + 6 + 3 * (1 << bpp) for _, bpp, _ in images)
    for n, (size, bpp, data) in enumerate(images):
        # data is a Windows icon image: header, palette, pixels, AND mask.
        colors = 1 << bpp
        pal = data[40:40 + 4 * colors]
        mask_len = row_bytes(size) * size
        pixels = data[40 + 4 * colors:-mask_len]

        def header(height, depth, at):
            return (struct.pack('<2sIhhI', b'CI', 26, size // 2, size // 2, at) +
                    struct.pack('<IHHHH', 12, size, height, 1, depth))

        # The masks: XOR (none) in the lower half, AND in the upper one.
        entry = header(size * 2, 1, head_size + len(bits)) + bytes((0, 0, 0, 255, 255, 255))
        bits += b'\0' * mask_len + data[-mask_len:]
        entry += header(size, bpp, head_size + len(bits))
        entry += b''.join(pal[i:i + 3] for i in range(0, len(pal), 4))
        bits += pixels
        after = 0 if n == len(images) - 1 else len(head) + 14 + len(entry)
        head += struct.pack('<2sIIHH', b'BA', 40, after, 0, 0) + entry
    return head + bits


def main():
    src = source_images(sys.argv[1])
    entries = []
    formats = ((32, 4), (16, 4), (32, 8), (16, 8), (48, 32), (32, 32), (16, 32))
    if '--win16' in sys.argv[3:]:
        formats = ((32, 4),)
    if '--os2' in sys.argv[3:]:
        formats = ((32, 8), (40, 8), (32, 4), (40, 4))
    for size, bpp in formats:
        img = src[size] if size in src else src[max(src)].resize((size, size), Image.LANCZOS)
        entries.append((size, bpp, bmp_image(img, bpp)))
    if '--os2' in sys.argv[3:]:
        open(sys.argv[2], 'wb').write(os2_icon(entries))
        return
    out = bytearray(struct.pack('<HHH', 0, 1, len(entries)))
    offset = 6 + 16 * len(entries)
    for size, bpp, data in entries:
        colors = (1 << bpp) if bpp < 8 else 0
        out += struct.pack('<BBBBHHII', size, size, colors, 0, 1, bpp, len(data), offset)
        offset += len(data)
    for _, _, data in entries:
        out += data
    open(sys.argv[2], 'wb').write(out)


if __name__ == '__main__':
    main()
