"""LHA -lh5- decoder and encoder (dictionary 8 KB), as used by Award BIOS modules."""
import heapq

DICBIT = 13
DICSIZ = 1 << DICBIT
MAXMATCH = 256
THRESHOLD = 3
NC = 255 + MAXMATCH + 2 - THRESHOLD  # 510
NP = DICBIT + 1                      # 14
NT = 16 + 3                          # 19
CBIT, PBIT, TBIT = 9, 4, 5


def crc16(data, crc=0):
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


# ---------------------------------------------------------------- decoder
class BitReader:
    def __init__(self, data):
        self.data, self.pos, self.buf, self.n = data, 0, 0, 0

    def bits(self, k):
        while self.n < k:
            b = self.data[self.pos] if self.pos < len(self.data) else 0
            self.pos += 1
            self.buf = (self.buf << 8) | b
            self.n += 8
        self.n -= k
        v = (self.buf >> self.n) & ((1 << k) - 1)
        self.buf &= (1 << self.n) - 1
        return v

    def peek(self, k):
        while self.n < k:
            b = self.data[self.pos] if self.pos < len(self.data) else 0
            self.pos += 1
            self.buf = (self.buf << 8) | b
            self.n += 8
        return (self.buf >> (self.n - k)) & ((1 << k) - 1)


def canon_codes(lens):
    codes = [0] * len(lens)
    code = 0
    for L in range(1, 17):
        for i, l in enumerate(lens):
            if l == L:
                codes[i] = code
                code += 1
        code <<= 1
    return codes


class Decoder:
    def __init__(self, lens, single=None):
        self.single = single
        self.map = {}
        if single is None:
            for i, (c, l) in enumerate(zip(canon_codes(lens), lens)):
                if l:
                    self.map[(l, c)] = i

    def read(self, br):
        if self.single is not None:
            return self.single
        code = 0
        for L in range(1, 17):
            code = (code << 1) | br.bits(1)
            s = self.map.get((L, code))
            if s is not None:
                return s
        raise ValueError("bad Huffman code")


def read_pt_len(br, nn, nbit, i_special):
    n = br.bits(nbit)
    if n == 0:
        return None, br.bits(nbit)
    lens = [0] * nn
    i = 0
    while i < n:
        c = br.bits(3)
        if c == 7:
            while br.bits(1):
                c += 1
        lens[i] = c
        i += 1
        if i == i_special:
            i += br.bits(2)
    return lens, None


def read_c_len(br, pt):
    n = br.bits(CBIT)
    if n == 0:
        return None, br.bits(CBIT)
    lens = [0] * NC
    i = 0
    while i < n:
        c = pt.read(br)
        if c <= 2:
            if c == 0:
                cnt = 1
            elif c == 1:
                cnt = br.bits(4) + 3
            else:
                cnt = br.bits(CBIT) + 20
            i += cnt
        else:
            lens[i] = c - 2
            i += 1
    return lens, None


def decode(data, size):
    br = BitReader(data)
    out = bytearray()
    while len(out) < size:
        blocksize = br.bits(16)
        lens, s = read_pt_len(br, NT, TBIT, 3)
        pt = Decoder(lens, s)
        lens, s = read_c_len(br, pt)
        cdec = Decoder(lens, s)
        lens, s = read_pt_len(br, NP, PBIT, -1)
        pdec = Decoder(lens, s)
        for _ in range(blocksize):
            if len(out) >= size:
                break
            c = cdec.read(br)
            if c < 256:
                out.append(c)
            else:
                length = c - 256 + THRESHOLD
                pc = pdec.read(br)
                p = pc if pc <= 1 else (1 << (pc - 1)) + br.bits(pc - 1)
                start = len(out) - p - 1
                for k in range(length):
                    out.append(out[start + k])
    return bytes(out[:size])


# ---------------------------------------------------------------- encoder
class BitWriter:
    def __init__(self):
        self.out, self.buf, self.n = bytearray(), 0, 0

    def put(self, k, v):
        if k == 0:
            return
        self.buf = (self.buf << k) | (v & ((1 << k) - 1))
        self.n += k
        while self.n >= 8:
            self.n -= 8
            self.out.append((self.buf >> self.n) & 0xFF)
        self.buf &= (1 << self.n) - 1

    def flush(self):
        if self.n:
            self.out.append((self.buf << (8 - self.n)) & 0xFF)
            self.n = self.buf = 0
        return bytes(self.out)


def huff_lens(freq, maxlen=16):
    """Length-limited Huffman code lengths (package-merge)."""
    syms = [(f, i) for i, f in enumerate(freq) if f]
    lens = [0] * len(freq)
    if len(syms) == 0:
        return lens
    if len(syms) == 1:
        lens[syms[0][1]] = 1
        return lens
    syms.sort()
    leaves = [(f, [i]) for f, i in syms]
    cur = list(leaves)
    for _ in range(maxlen - 1):
        pk = []
        for j in range(0, len(cur) - 1, 2):
            pk.append((cur[j][0] + cur[j + 1][0], cur[j][1] + cur[j + 1][1]))
        cur = sorted(leaves + pk, key=lambda x: x[0])
    for f, items in cur[:2 * len(syms) - 2]:
        for i in items:
            lens[i] += 1
    return lens


def find_matches(data):
    """Greedy LZSS with one-step lazy matching; returns list of (literal) ints or (len, dist-1)."""
    n = len(data)
    head = {}
    prev = [-1] * n
    toks = []

    def insert(i):
        if i + 2 < n:
            k = data[i:i + 3]
            prev[i] = head.get(k, -1)
            head[k] = i

    def best(i):
        if i + 2 >= n:
            return 0, 0
        k = data[i:i + 3]
        j = head.get(k, -1)
        bl, bd = 0, 0
        limit = min(MAXMATCH, n - i)
        chain = 256
        while j >= 0 and i - j <= DICSIZ and chain:
            if data[j + bl] == data[i + bl] if bl < limit else False:
                l = 0
                while l < limit and data[j + l] == data[i + l]:
                    l += 1
                if l > bl:
                    bl, bd = l, i - j
                    if l == limit:
                        break
            j = prev[j]
            chain -= 1
        return bl, bd

    i = 0
    while i < n:
        bl, bd = best(i)
        if bl >= THRESHOLD and i + 1 < n:
            insert(i)
            nl, nd = best(i + 1)
            if nl > bl + 1:
                toks.append(data[i])
                i += 1
                continue
            for k in range(1, bl):
                insert(i + k)
            toks.append((bl, bd - 1))
            i += bl
            continue
        if bl >= THRESHOLD:
            for k in range(bl):
                insert(i + k)
            toks.append((bl, bd - 1))
            i += bl
        else:
            insert(i)
            toks.append(data[i])
            i += 1
    return toks


def pbits(p):
    return p.bit_length()


def write_pt_len(bw, lens, nbit, i_special):
    n = len(lens)
    while n > 0 and lens[n - 1] == 0:
        n -= 1
    bw.put(nbit, n)
    i = 0
    while i < n:
        k = lens[i]
        if k <= 6:
            bw.put(3, k)
        else:
            bw.put(k - 3, (1 << (k - 3)) - 2)
        i += 1
        if i == i_special:
            j = i
            while j < 6 and lens[j] == 0:
                j += 1
            bw.put(2, j - i)
            i = j


def c_len_symbols(clens):
    n = len(clens)
    while n > 0 and clens[n - 1] == 0:
        n -= 1
    out = []
    i = 0
    while i < n:
        k = clens[i]
        i += 1
        if k == 0:
            cnt = 1
            while i < n and clens[i] == 0:
                i += 1
                cnt += 1
            if cnt <= 2:
                out += [(0, None)] * cnt
            elif cnt <= 18:
                out.append((1, (4, cnt - 3)))
            elif cnt == 19:
                out.append((0, None))
                out.append((1, (4, 15)))
            else:
                out.append((2, (CBIT, cnt - 20)))
        else:
            out.append((k + 2, None))
    return n, out


def encode(data, blockmax=0x4000):
    toks = find_matches(data)
    bw = BitWriter()
    for b0 in range(0, len(toks), blockmax):
        blk = toks[b0:b0 + blockmax]
        cf = [0] * NC
        pf = [0] * NP
        for t in blk:
            if isinstance(t, int):
                cf[t] += 1
            else:
                cf[256 + t[0] - THRESHOLD] += 1
                pf[pbits(t[1])] += 1
        bw.put(16, len(blk))
        cused = [i for i, f in enumerate(cf) if f]
        if len(cused) == 1:
            bw.put(TBIT, 0); bw.put(TBIT, 0)
            bw.put(CBIT, 0); bw.put(CBIT, cused[0])
            ccodes = clens = None
        else:
            clens = huff_lens(cf)
            ccodes = canon_codes(clens)
            n, syms = c_len_symbols(clens)
            tf = [0] * NT
            for s, _ in syms:
                tf[s] += 1
            tused = [i for i, f in enumerate(tf) if f]
            if len(tused) == 1:
                bw.put(TBIT, 0); bw.put(TBIT, tused[0])
                tcodes = tlens = None
            else:
                tlens = huff_lens(tf)
                tcodes = canon_codes(tlens)
                write_pt_len(bw, tlens, TBIT, 3)
            bw.put(CBIT, n)
            for s, extra in syms:
                if tcodes:
                    bw.put(tlens[s], tcodes[s])
                if extra:
                    bw.put(*extra)
        pused = [i for i, f in enumerate(pf) if f]
        if len(pused) <= 1:
            bw.put(PBIT, 0); bw.put(PBIT, pused[0] if pused else 0)
            pcodes = plens = None
        else:
            plens = huff_lens(pf)
            pcodes = canon_codes(plens)
            write_pt_len(bw, plens, PBIT, -1)
        for t in blk:
            c = t if isinstance(t, int) else 256 + t[0] - THRESHOLD
            if ccodes:
                bw.put(clens[c], ccodes[c])
            if not isinstance(t, int):
                pc = pbits(t[1])
                if pcodes:
                    bw.put(plens[pc], pcodes[pc])
                if pc > 1:
                    bw.put(pc - 1, t[1])
    return bw.flush()
