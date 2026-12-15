/*
 * Beige: unit tests for the Intel 82810 / 82810-DC100 / 82810E GMCH
 * (src/chipset/intel_i815.c, the 810 variants).
 *
 * intel_i815.c is included whole, so its PCI handlers can be called
 * directly; the memory map, SMRAM, PCI and the graphics device are fakes
 * that record what the GMCH asks of them. The register facts are those of
 * the 82810/82810-DC100 datasheet (290656-002) and the 82810E datasheet
 * (290676-002), the revision IDs those of their specification updates
 * (290659-003, 290694-003). Each check prints and counts its failure; the
 * program returns non-zero if any failed.
 */
#include "../../src/chipset/intel_i815.c"

/* ---------------------------------------------------------------- fakes */

uint32_t mem_size = 128 * 1024; /* KB */
double   cpu_busspeed = 100000000.0;
int      cpu_cache_ext_enabled;
int      shadowbios;

const device_t i815_agp_device = { .name = "i815 AGP (fake)" };
const device_t agpgart_device  = { .name = "AGP GART (fake)" };

#define PAGES (512 * 256) /* 512 MB of 4 KB pages */
static uint16_t page_state[PAGES]; /* normal (non-SMM) accesses, mode 0 */
static uint16_t smm_state[PAGES];

void
mem_set_access(uint8_t bitmap, int mode, uint32_t base, uint32_t size, uint16_t access)
{
    if (mode != 0)
        return;
    for (uint32_t a = base; (a < base + size) && ((a >> 12) < PAGES); a += 0x1000) {
        if (bitmap & ACCESS_NORMAL)
            page_state[a >> 12] = access;
        if (bitmap & ACCESS_SMM)
            smm_state[a >> 12] = access;
    }
}

void mem_invalidate_range(UNUSED(uint32_t s), UNUSED(uint32_t e)) { }
void flushmmucache(void) { }
void flushmmucache_nopc(void) { }
void cpu_update_waitstates(void) { }
static int pci_speed;
void cpu_set_pci_speed(int speed) { pci_speed = speed; }
void cpu_set_agp_speed(UNUSED(int speed)) { }
void pclog_ex(UNUSED(const char *fmt), UNUSED(va_list ap)) { }

static void *device_added;
void *
device_add(const device_t *d)
{
    device_added = (void *) d;
    return NULL;
}

void
pci_add_card(UNUSED(uint8_t t), UNUSED(uint8_t (*r)(int, int, int, void *)),
             UNUSED(void (*w)(int, int, int, uint8_t, void *)), UNUSED(void *p), uint8_t *slot)
{
    *slot = 0;
}
void pci_bridge_set_hidden(UNUSED(void *p), UNUSED(int h)) { }
void agpgart_set_aperture(UNUSED(agpgart_t *d), UNUSED(uint32_t b), UNUSED(uint32_t s), UNUSED(int e)) { }
void agpgart_set_gart(UNUSED(agpgart_t *d), UNUSED(uint32_t b)) { }

/* SMRAM: each slot remembers its window. */
static smram_t smrams[3];
static int     smram_count;
static int     smram_on[3];

smram_t *
smram_add(void)
{
    return &smrams[smram_count++];
}
void smram_del(UNUSED(smram_t *s)) { }
void
smram_enable(smram_t *s, uint32_t host_base, uint32_t ram_base, uint32_t size, UNUSED(int fn), UNUSED(int fs))
{
    s->host_base           = host_base;
    s->ram_base            = ram_base;
    s->size                = size;
    smram_on[s - smrams]   = 1;
}
void
smram_disable(smram_t *s)
{
    smram_on[s - smrams] = 0;
}
int
smram_enabled(smram_t *s)
{
    return smram_on[s - smrams];
}

/* The graphics device's view. */
static int      gfx_enabled;
static uint32_t gfx_base;
static uint32_t gfx_size;
static int      gfx_32m;

void
i81x_gmch_update(int enabled, uint32_t stolen_base, uint32_t stolen_size, int aperture_32m)
{
    gfx_enabled = enabled;
    gfx_base    = stolen_base;
    gfx_size    = stolen_size;
    gfx_32m     = aperture_32m;
}

/* ---------------------------------------------------------------- checks */

static int failures;

#define CHECK(cond, ...)                         \
    do {                                         \
        if (!(cond)) {                           \
            printf("FAIL %s:%d: ", __func__, __LINE__); \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
            failures++;                          \
        }                                        \
    } while (0)

static i815_t *
make(const device_t *d, uint32_t mb)
{
    mem_size    = mb * 1024;
    smram_count = 0;
    memset(smram_on, 0, sizeof(smram_on));
    memset(page_state, 0, sizeof(page_state));
    memset(smm_state, 0, sizeof(smm_state));
    gfx_enabled = -1;
    return (i815_t *) i815_init(d);
}

static uint8_t
rd(i815_t *dev, int addr)
{
    return i815_read(0, addr, 1, dev);
}

static void
wr(i815_t *dev, int addr, uint8_t val)
{
    i815_write(0, addr, 1, val, dev);
}

static void
test_ids(void)
{
    static const struct {
        const device_t *d;
        uint16_t        did;
        uint8_t         dramt;
    } parts[] = {
        { &i810_device, 0x7120, 0x08 }, { &i810dc_device, 0x7122, 0x08 }, { &i810e_device, 0x7124, 0x00 }
    };

    for (int i = 0; i < 3; i++) {
        i815_t *dev = make(parts[i].d, 128);

        CHECK((rd(dev, 0) | (rd(dev, 1) << 8)) == 0x8086, "%s VID", parts[i].d->name);
        CHECK((rd(dev, 2) | (rd(dev, 3) << 8)) == parts[i].did, "%s DID %02X%02X", parts[i].d->name, rd(dev, 3), rd(dev, 2));
        CHECK(rd(dev, 0x08) == 0x03, "%s RID (A3)", parts[i].d->name);
        CHECK((rd(dev, 0x0a) == 0x00) && (rd(dev, 0x0b) == 0x06), "%s class 0600h", parts[i].d->name);
        /* Table 3: PCICMD 0006h, PCISTS 0080h, no capability pointer. */
        CHECK(rd(dev, 0x04) == 0x06 && rd(dev, 0x05) == 0x00, "%s PCICMD", parts[i].d->name);
        CHECK(rd(dev, 0x06) == 0x80 && rd(dev, 0x07) == 0x00, "%s PCISTS", parts[i].d->name);
        CHECK(rd(dev, 0x34) == 0x00, "%s CAPPTR", parts[i].d->name);
        CHECK(rd(dev, 0x50) == 0x60, "%s GMCHCFG default 60h", parts[i].d->name);
        CHECK(rd(dev, 0x53) == parts[i].dramt, "%s DRAMT default %02X", parts[i].d->name, rd(dev, 0x53));
        CHECK(rd(dev, 0x92) == 0xff && rd(dev, 0x93) == 0xff, "%s BUFF_SC FFFFh", parts[i].d->name);
        /* No AGP bridge, no GART. */
        CHECK(dev->agp_bridge == NULL && dev->agpgart == NULL, "%s has no AGP", parts[i].d->name);
        i815_close(dev);
    }
}

static void
test_pcicmd(void)
{
    i815_t *dev = make(&i810_device, 64);

    wr(dev, 0x04, 0x00);
    wr(dev, 0x05, 0xff);
    CHECK(rd(dev, 0x04) == 0x06, "PCICMD 7:0 read-only, %02X", rd(dev, 0x04));
    CHECK(rd(dev, 0x05) == 0x01, "PCICMD SERRE alone, %02X", rd(dev, 0x05));
    dev->regs[0x07] = 0x70;
    wr(dev, 0x07, 0x50);
    CHECK(rd(dev, 0x07) == 0x20, "PCISTS R/WC, %02X", rd(dev, 0x07));
    i815_close(dev);
}

static void
test_gmchcfg(void)
{
    i815_t *dev = make(&i810_device, 64);

    wr(dev, 0x50, 0x00);
    CHECK(rd(dev, 0x50) == 0x20, "GMCHCFG bit 5 reserved, reads 1: %02X", rd(dev, 0x50));
    wr(dev, 0x50, 0xff);
    CHECK(rd(dev, 0x50) == 0x6b, "810 GMCHCFG has no LMFS: %02X", rd(dev, 0x50));
    i815_close(dev);

    dev = make(&i810e_device, 64);
    wr(dev, 0x50, 0xff);
    CHECK(rd(dev, 0x50) == 0x7b, "810E GMCHCFG LMFS: %02X", rd(dev, 0x50));
    i815_close(dev);
}

static void
test_pam(void)
{
    i815_t *dev = make(&i810_device, 64);
    const uint16_t rw = MEM_READ_INTERNAL | MEM_WRITE_INTERNAL;
    const uint16_t ro = MEM_READ_INTERNAL | MEM_WRITE_EXTANY;
    const uint16_t wo = MEM_READ_EXTANY | MEM_WRITE_INTERNAL;
    const uint16_t ext = MEM_READ_EXTANY | MEM_WRITE_EXTANY;

    CHECK(page_state[0xc0] == ext && page_state[0xf0] == ext, "PAMR 00h: C-F to the hub");
    /* C RW, D WO, E RO, F RW */
    wr(dev, 0x51, 0xdb);
    CHECK(page_state[0xc0] == rw && page_state[0xcf] == rw, "C segment RW");
    CHECK(page_state[0xd0] == wo, "D segment WO");
    CHECK(page_state[0xe8] == ro, "E segment RO");
    CHECK(page_state[0xff] == rw, "F segment RW");
    CHECK(shadowbios == 1, "shadowbios with F read");
    /* The D8 hole wins over PAM (D8HEN), then the CD hole alone. */
    wr(dev, 0x50, 0x62);
    CHECK(page_state[0xd4] == wo && page_state[0xd8] == ext && page_state[0xdf] == ext, "D8 hole");
    wr(dev, 0x50, 0x61);
    CHECK(page_state[0xd8] == wo && page_state[0xdc] == ext, "CD hole");
    wr(dev, 0x51, 0x00);
    CHECK(shadowbios == 0 && page_state[0xff] == ext, "PAMR back to 00h");
    i815_close(dev);
}

static void
test_drp(void)
{
    i815_t *dev = make(&i810_device, 128);

    /* Before DRP is written the machine's memory is decoded. */
    CHECK(dev->tom == (128u << 20), "TOM before DRP");
    /* DIMM0 64 MB (9), DIMM1 none: memory above 64 MB goes to the hub. */
    wr(dev, 0x52, 0x09);
    CHECK(dev->tom == (64u << 20), "DRP 09h: TOM 64 MB, %08X", dev->tom);
    CHECK(page_state[(64 << 8)] == (MEM_READ_EXTANY | MEM_WRITE_EXTANY), "above TOM to the hub");
    /* Both DIMMs 64 MB: all 128 MB. */
    wr(dev, 0x52, 0x99);
    CHECK(dev->tom == (128u << 20), "DRP 99h: TOM 128 MB");
    CHECK(page_state[(64 << 8)] == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL), "64 MB back to DRAM");
    /* A DRP larger than the memory fitted decodes what is there. */
    wr(dev, 0x52, 0xff);
    CHECK(dev->tom == (128u << 20), "DRP FFh clamps to the memory fitted");
    /* Table 4: 24, 48, 96 and 192 MB single-sided codes. */
    wr(dev, 0x52, 0x05);
    CHECK(dev->tom == (24u << 20), "DRP 05h: 24 MB");
    wr(dev, 0x52, 0x08);
    CHECK(dev->tom == (48u << 20), "DRP 08h: 48 MB");
    wr(dev, 0x52, 0x0b);
    CHECK(dev->tom == (96u << 20), "DRP 0Bh: 96 MB");
    /* D_LCK makes DRP read-only. */
    wr(dev, 0x52, 0x09);
    wr(dev, 0x70, 0x02);
    wr(dev, 0x52, 0x99);
    CHECK(rd(dev, 0x52) == 0x09, "DRP locked by D_LCK");
    i815_close(dev);
}

static void
test_smram_gms(void)
{
    i815_t *dev = make(&i810_device, 64);

    wr(dev, 0x52, 0x09); /* 64 MB */
    CHECK(gfx_enabled == 0, "graphics off with GMS 00");
    /* GMS 512 KB, TSEG 1 MB: graphics memory below TSEG. */
    wr(dev, 0x70, 0x80 | 0x30);
    CHECK(smram_on[1] && smrams[1].host_base == (63u << 20) && smrams[1].size == 0x100000, "TSEG 1 MB at 63 MB");
    CHECK(gfx_enabled == 1 && gfx_size == 0x80000 && gfx_base == (63u << 20) - 0x80000,
          "GMS 512 KB below TSEG: %i %08X %08X", gfx_enabled, gfx_base, gfx_size);
    CHECK(page_state[gfx_base >> 12] == (MEM_READ_EXTANY | MEM_WRITE_EXTANY), "stolen block off DRAM");
    /* GMS 1 MB, no TSEG. */
    wr(dev, 0x70, 0xc0);
    CHECK(gfx_enabled == 1 && gfx_size == 0x100000 && gfx_base == (63u << 20), "GMS 1 MB at the top");
    CHECK(!smram_on[1], "TSEG off");
    /* MISCC bit 0: the 32 MB aperture; P_LCK locks 7:3. */
    wr(dev, 0x72, 0xf9);
    CHECK(rd(dev, 0x72) == 0xf9 && gfx_32m == 1, "MISCC %02X", rd(dev, 0x72));
    wr(dev, 0x72, 0x00);
    CHECK(rd(dev, 0x72) == 0xf8 && gfx_32m == 0, "MISCC 7:3 locked by P_LCK, %02X", rd(dev, 0x72));
    /* LSMM 11: the A and B segments are SMRAM. */
    wr(dev, 0x70, 0xcc);
    CHECK(smram_on[0] && smrams[0].host_base == 0xa0000 && smrams[0].size == 0x20000, "LSMM 11");
    i815_close(dev);
}

static void
test_misc(void)
{
    i815_t *dev = make(&i810_device, 64);

    wr(dev, 0x80, 0xff);
    CHECK(rd(dev, 0x80) == 0x06, "810 MISCC2 %02X", rd(dev, 0x80));
    wr(dev, 0x2c, 0x34);
    wr(dev, 0x2f, 0x12);
    wr(dev, 0x2c, 0x56);
    CHECK(rd(dev, 0x2c) == 0x34 && rd(dev, 0x2f) == 0x12, "SVID/SID write once");
    wr(dev, 0x58, 0xff);
    CHECK(rd(dev, 0x58) == 0x80 && page_state[0xf00] == (MEM_READ_EXTANY | MEM_WRITE_EXTANY), "15-16 MB hole");
    i815_reset(dev);
    CHECK(rd(dev, 0x58) == 0x00 && page_state[0xf00] == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL), "hole closed at reset");
    i815_close(dev);

    dev = make(&i810e_device, 64);
    wr(dev, 0x80, 0xff);
    CHECK(rd(dev, 0x80) == 0xc6, "810E MISCC2 %02X", rd(dev, 0x80));
    i815_close(dev);
}

static void
test_pci_clock(void)
{
    i815_t *dev;

    cpu_busspeed = 66666666.0;
    dev          = make(&i810_device, 64);
    CHECK(pci_speed == 33333333, "66 MHz host: PCI %i", pci_speed);
    i815_close(dev);
    cpu_busspeed = 133333333.0;
    dev          = make(&i810e_device, 64);
    CHECK(pci_speed == 33333333, "133 MHz host: PCI %i", pci_speed);
    i815_close(dev);
    cpu_busspeed = 100000000.0;
}

int
main(void)
{
    test_ids();
    test_pcicmd();
    test_gmchcfg();
    test_pam();
    test_drp();
    test_smram_gms();
    test_misc();
    test_pci_clock();

    if (failures)
        printf("%d failure(s)\n", failures);
    else
        printf("i810 GMCH: all passed\n");
    return failures ? 1 : 0;
}
