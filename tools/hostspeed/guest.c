/*
 * Beige    The guest code of the host speed test (src/hostspeed.c): what a
 *          game's frame is made of, over and over -- a byte decoder, a hash
 *          chain, a table-driven interpreter with indirect calls, a sort,
 *          span drawing and block copies, x87 vertex transforms and, on a
 *          CPU with SSE, the same transforms and lighting in SSE.
 *
 *          Built by build.sh into src/include/beige/hostspeed_guest.h.
 */
typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;

#define N_VERT  1024
#define N_SORT  1024
#define W       320
#define H       200
#define POOL    (256 * 1024)

static u8    pool[POOL];
static u8    out[POOL];
static u16   screen[W * H];
static u16   back[W * H];
static u16   tex[64 * 64];
static u32   keys[N_SORT];
static float vin[N_VERT][4] __attribute__((aligned(16)));
static float vout[N_VERT][4] __attribute__((aligned(16)));
static u32   hash_head[4096];
static u32   hash_next[8192];

/* Read by the host: frames done, and a checksum of what they made. */
volatile u32 result[4] __attribute__((section(".result")));

static u32 seed = 12345;

static u32
rnd(void)
{
    seed = seed * 1103515245u + 12345u;
    return seed >> 8;
}

static u32
decode(u32 from)
{
    const u8 *s   = pool + from;
    u8       *d   = out;
    u32       sum = 0;

    for (int i = 0; i < 2048; i++) {
        u32 c = *s++;
        if (c < 160)
            *d++ = (u8) c;
        else if (c < 224) {
            u32 n   = (c & 15) + 3;
            u32 off = *s++ + 1;
            if ((u32) (d - out) < off)
                off = 1;
            if (d == out)
                *d++ = 0;
            while (n--) {
                *d = d[-(int) off];
                d++;
            }
        } else {
            sum = (sum << 5) + (sum >> 27) + c;
        }
    }
    for (u8 *p = out; p < d; p += 4)
        sum += *(u32 *) p;
    return sum;
}

static u32
hashes(void)
{
    u32 found = 0;

    for (u32 i = 0; i < 4096; i++)
        hash_head[i] = 0;
    for (u32 i = 1; i < 2048; i++) {
        u32 k = (*(u32 *) (pool + i * 7) * 2654435761u) >> 20;
        for (u32 n = hash_head[k]; n; n = hash_next[n])
            if (*(u16 *) (pool + n * 7) == *(u16 *) (pool + i * 7)) {
                found++;
                break;
            }
        hash_next[i] = hash_head[k];
        hash_head[k] = i;
    }
    return found;
}

static u32 vm_r[8];
static void __attribute__((noinline)) op_add(u32 a, u32 b) { vm_r[a] += vm_r[b]; }
static void __attribute__((noinline)) op_xor(u32 a, u32 b) { vm_r[a] ^= vm_r[b] + 0x9e3779b9u; }
static void __attribute__((noinline)) op_mul(u32 a, u32 b) { vm_r[a] *= vm_r[b] | 1; }
static void __attribute__((noinline)) op_rot(u32 a, u32 b) { u32 n = vm_r[b] & 15; vm_r[a] = (vm_r[a] << n) | (vm_r[a] >> (31 - n)); }
static void __attribute__((noinline)) op_load(u32 a, u32 b) { vm_r[a] = *(u32 *) (pool + (vm_r[b] & (POOL - 4))); }
static void __attribute__((noinline)) op_store(u32 a, u32 b) { *(u32 *) (out + (vm_r[b] & (POOL - 4))) = vm_r[a]; }
static void __attribute__((noinline)) op_min(u32 a, u32 b) { if (vm_r[b] < vm_r[a]) vm_r[a] = vm_r[b] + 7; }
static void __attribute__((noinline)) op_cnt(u32 a, u32 b) { if (vm_r[a] & 1) vm_r[b]++; else vm_r[b] -= 3; }
static void (*const ops[8])(u32, u32) = { op_add, op_xor, op_mul, op_rot, op_load, op_store, op_min, op_cnt };

static u32
interpreter(u32 from)
{
    for (int i = 0; i < 2048; i++) {
        u32 c = *(u16 *) (pool + from + i * 2);
        ops[c & 7]((c >> 3) & 7, (c >> 6) & 7);
    }
    return vm_r[0] ^ vm_r[5];
}

static u32
sorter(void)
{
    for (int i = 0; i < N_SORT; i++)
        keys[i] = rnd();
    for (int gap = N_SORT / 2; gap; gap >>= 1)
        for (int i = gap; i < N_SORT; i++) {
            u32 k = keys[i];
            int j = i;
            for (; (j >= gap) && (keys[j - gap] > k); j -= gap)
                keys[j] = keys[j - gap];
            keys[j] = k;
        }
    return keys[N_SORT / 2];
}

static u32
spans(u32 t)
{
    u32 sum = 0;

    for (int y = 0; y < H; y += 2) {
        u32  u  = t * 977 + y * 301;
        u32  v  = t * 431 + y * 733;
        u16 *d  = back + y * W;
        u32  zd = y << 4;
        for (int x = 0; x < W; x++) {
            u16 c = tex[((v >> 10) & 0xfc0) | ((u >> 16) & 63)];
            if (c > zd)
                d[x] = ((c >> 1) & 0x7bef) + ((d[x] >> 1) & 0x7bef);
            u += 0x9000;
            v += 0x2300;
        }
    }
    __asm__ volatile("cld; rep movsl"
                     : : "S"(back), "D"(screen), "c"(W * H / 2) : "memory", "cc");
    sum = screen[(t * 37) % (W * H)];
    return sum;
}

static void
transform(const float *m, float light)
{
    for (int i = 0; i < N_VERT; i++) {
        float x = vin[i][0];
        float y = vin[i][1];
        float z = vin[i][2];
        float w = 1.0f / (m[3] * x + m[7] * y + m[11] * z + m[15]);
        float l = (x * m[0] + y * m[5] + z * m[10]) * light;

        if (l < 0.0f)
            l = 0.0f;
        vout[i][0] = (m[0] * x + m[4] * y + m[8] * z + m[12]) * w;
        vout[i][1] = (m[1] * x + m[5] * y + m[9] * z + m[13]) * w;
        vout[i][2] = (m[2] * x + m[6] * y + m[10] * z + m[14]) * w;
        vout[i][3] = l;
    }
}

extern void transform_sse(const float *m, float light, const float *in, float *o, int n);

void
guest_main(u32 sse)
{
    static float m[16] __attribute__((aligned(16)));

    for (u32 i = 0; i < POOL; i++)
        pool[i] = (u8) rnd();
    for (u32 i = 0; i < 64 * 64; i++)
        tex[i] = (u16) rnd();
    for (u32 i = 0; i < N_VERT; i++) {
        for (u32 j = 0; j < 3; j++)
            vin[i][j] = (float) (int) (rnd() & 1023) * 0.01f - 5.0f;
        vin[i][3] = 1.0f;
    }
    for (int i = 0; i < 8; i++)
        vm_r[i] = rnd();

    for (u32 f = 0;; f++) {
        u32 at  = (f * 4099) & (POOL / 2 - 1);
        u32 sum = decode(at);

        sum += hashes();
        sum ^= interpreter(at);
        sum += sorter();
        sum ^= spans(f);

        for (int i = 0; i < 16; i++)
            m[i] = (float) (int) ((i * 5 + f) & 7) * 0.125f;
        m[3] = m[7] = 0.01f;
        m[11] = 0.02f;
        m[15] = 10.0f;
        /* Three lights: the share of floating point a game's frame has. */
        for (int l = 0; l < 3; l++) {
            if (sse)
                transform_sse(m, 0.5f + l, &vin[0][0], &vout[0][0], N_VERT);
            else
                transform(m, 0.5f + l);
        }
        sum += *(u32 *) &vout[f & (N_VERT - 1)][0];
        result[1] ^= sum;
        result[0]++;
    }
}
