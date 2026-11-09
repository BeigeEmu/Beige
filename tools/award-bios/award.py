"""Award 4.51 BIOS image: list, extract and replace -lh5- modules."""
import re
import lh5


def modules(img):
    out = []
    for m in re.finditer(rb'-lh5-', img):
        o = m.start() - 2
        hs = img[o]
        if sum(img[o + 2:o + 2 + hs]) & 0xFF != img[o + 1]:
            continue
        csz = int.from_bytes(img[o + 7:o + 11], 'little')
        osz = int.from_bytes(img[o + 11:o + 15], 'little')
        nl = img[o + 21]
        name = img[o + 22:o + 22 + nl]
        crc = int.from_bytes(img[o + 22 + nl:o + 24 + nl], 'little')
        data_off = o + 2 + hs
        out.append(dict(off=o, hs=hs, csz=csz, osz=osz, name=name, crc=crc,
                        data_off=data_off, end=data_off + csz))
    return out


def extract(img, mod):
    data = lh5.decode(img[mod['data_off']:mod['end']], mod['osz'])
    if lh5.crc16(data) != mod['crc']:
        raise ValueError("CRC mismatch in %r" % mod['name'])
    return data


def replace(img, mod, new_data, limit):
    """Recompress new_data into mod's place. limit = first byte that must not be touched."""
    img = bytearray(img)
    o, hs = mod['off'], mod['hs']
    comp = lh5.encode(new_data)
    if lh5.decode(comp, len(new_data)) != new_data:
        raise ValueError("encoder round trip failed")
    hdr = bytearray(img[o:o + 2 + hs])
    hdr[7:11] = len(comp).to_bytes(4, 'little')
    hdr[11:15] = len(new_data).to_bytes(4, 'little')
    nl = hdr[21]
    hdr[22 + nl:24 + nl] = lh5.crc16(new_data).to_bytes(2, 'little')
    hdr[1] = sum(hdr[2:2 + hs]) & 0xFF
    end = o + 2 + hs + len(comp)
    old_end = mod['end']
    # old: [hdr][data][00][sum]; clear the old tail through the old checksum byte
    for i in range(o, max(old_end + 2, end + 2)):
        img[i] = 0xFF
    if end + 2 > limit:
        raise ValueError("does not fit: ends at %X, limit %X" % (end + 2, limit))
    img[o:o + 2 + hs] = hdr
    img[o + 2 + hs:end] = comp
    img[end] = 0x00
    img[end + 1] = sum(img[o:end]) & 0xFF
    return bytes(img), len(comp)
