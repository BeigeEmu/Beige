/* Tests for the DiskOnChip socket of the TS-3x00 boards. The board logic, the
 * 386EX's chip select unit and the DiskOnChip are included directly, with the
 * memory mappings and the rest of the machine replaced by stubs. */
#ifdef _WIN32
#    include <direct.h>
#    define path_mkdir(path) _mkdir(path)
#else
#    include <sys/stat.h>
#    include <unistd.h>
#    define path_mkdir(path) mkdir(path, 0777)
#endif
#include "../../src/device/nand.c"
#include "../../src/disk/hdd_file_io.c"

/* How many flash arrays are open, to see that each is closed. */
static int arrays;

static nand_t *
count_open(const nand_part_t *part, int chips, const char *path)
{
    nand_t *ret = nand_open(part, chips, path);

    arrays += (ret != NULL);

    return ret;
}

static void
count_close(nand_t *nand)
{
    arrays -= (nand != NULL);
    nand_close(nand);
}

#define nand_open  count_open
#define nand_close count_close

#include "../../src/device/diskonchip.c"
#include "../../src/device/diskonchip_format.c"
static const doc_model_t *test_get_model(int id);
#define doc_get_model test_get_model
#include "../../src/device/diskonchip_socket.c"
#undef doc_get_model
#include "../../src/chipset/intel_386ex_csu.c"
#include "../../src/machine/m_at_386ex.c"
#include "../../src/timer.c"

#define IMAGE    "diskonchip_onboard_md2200_d08.img"
#define MHZ      25
#define RAM_SIZE (2048 * 1024)
#define GRANULE  MEM_GRANULARITY_SIZE

cpu_state_t cpu_states[1]; /* cpu_state is (*cpu_cur): processor 0 here */
uint64_t    tsc;
int         cpu_use_dynarec;
void      (*cpu_smm_change_hook)(void *priv);
void       *cpu_smm_change_priv;

/* The machine. */
int             bios_only;
int             gfxcard[GFXCARD_MAX];
int             machine;
const machine_t machines[1];
uint8_t        *ram;
uint8_t        *rom;
uint32_t        biosmask;
uint32_t        mem_size;
page_t         *pages;
uint64_t       *byte_dirty_mask;
uint64_t       *byte_code_present_mask;
mem_mapping_t   ram_low_mapping;
mem_mapping_t   ram_mid_mapping;
mem_mapping_t   bios_mapping;
mem_mapping_t   bios_high_mapping;
char            usr_path[1024] = "./";
CPU            *cpu_s;

const device_t amd_flash_29f040a_device;
const device_t amd_flash_29f080a_device;
const device_t board_led_device;
const device_t hd44780_device;
const device_t i386ex_device;
const device_t nvr_at_device;
const device_t port_92_device;

static int         failures;
static int         doc_model;
static const char *firmware = "none";
static const char *image    = "";
static int         warnings;
static const char *opened; /* The last ROM file asked for, but the boot ROM... */
static int         no_boot_rom; /* ...which is not there if this is set. */

/* The mappings, in the order they were added: the last one wins. */
#define MAX_MAPPINGS 64
static mem_mapping_t *mappings[MAX_MAPPINGS];
static int            num_mappings;
static uint16_t       state[TS3X00_ADDR_SPACE / GRANULE];

#define CHECK(expr)                                                 \
    do {                                                            \
        if (!(expr)) {                                              \
            fprintf(stderr, "%s:%i: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                             \
        }                                                           \
    } while (0)

void video_record_tsc_changed(UNUSED(uint64_t new_tsc)) { }
void pclog(UNUSED(const char *fmt), ...) { }
void fatal(const char *fmt, ...) { fprintf(stderr, "fatal: %s", fmt); exit(1); }
FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
void plat_remove(char *path) { remove(path); }
uint8_t random_generate(void) { return 0x00; }
void rivatimer_init(void) { }
int path_abs(char *path) { return (path[0] == '/') || ((path[0] != 0) && (path[1] == ':')); }
int plat_file_check(const char *path) { FILE *fp = fopen(path, "rb"); if (fp != NULL) fclose(fp); return fp != NULL; }
int rom_present(UNUSED(const char *fn)) { return 0; }
void warning(UNUSED(const char *fmt), ...) { warnings++; }

FILE *
rom_fopen(const char *path, UNUSED(char *mode))
{
    static const uint8_t boot_rom[128] = { 0x55, 0xaa, 0x10 };
    FILE                *fp;

    if (strcmp(path, DOC_BOOT_ROM_FILE)) {
        opened = path;
        return NULL;
    }

    fp = no_boot_rom ? NULL : tmpfile();
    if (fp != NULL) {
        fwrite(boot_rom, 1, sizeof(boot_rom), fp);
        rewind(fp);
    }

    return fp;
}

int bios_load(UNUSED(const char *fn1), UNUSED(const char *fn2), UNUSED(uint32_t addr), UNUSED(int sz), UNUSED(int off), UNUSED(int flags)) { return 1; }

void *device_add(UNUSED(const device_t *dev)) { return NULL; }
void *device_add_params(UNUSED(const device_t *dev), UNUSED(void *params)) { return NULL; }
void *device_get_priv(UNUSED(const device_t *dev)) { return NULL; }

int
device_get_config_int(const char *name)
{
    return !strcmp(name, "doc_model") ? doc_model : !strcmp(name, "jp3");
}

const char *
device_get_config_string(const char *name)
{
    CHECK(!strcmp(name, "doc_image"));
    return image;
}

const char *
device_get_config_bios(const char *name)
{
    CHECK(!strcmp(name, "doc_firmware"));
    return firmware;
}

/* As in device.c: a name that is not known gets the default. */
const char *
device_get_bios_file(const device_t *dev, const char *name, unsigned int num)
{
    for (const device_config_t *cfg = dev->config; cfg->type != CONFIG_END; cfg++) {
        if (cfg->type != CONFIG_BIOS)
            continue;
        for (int i = 0; cfg->bios[i].files_no != 0; i++) {
            if (!strcmp(cfg->bios[i].internal_name, name))
                return (num < (unsigned int) cfg->bios[i].files_no) ? cfg->bios[i].files[num] : NULL;
        }
        if (strcmp(name, cfg->default_string))
            return device_get_bios_file(dev, cfg->default_string, num);
    }

    return NULL;
}

void
mem_mapping_add(mem_mapping_t *map, uint32_t addr, uint32_t size,
                uint8_t (*read_b)(uint32_t addr, void *priv),
                uint16_t (*read_w)(uint32_t addr, void *priv),
                uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec, uint32_t flags, void *priv)
{
    CHECK(num_mappings < MAX_MAPPINGS);
    *map                     = (mem_mapping_t) { .enable = 1, .base = addr, .size = size, .mask = 0xffffffff,
                                                 .read_b = read_b, .read_w = read_w, .read_l = read_l,
                                                 .write_b = write_b, .write_w = write_w, .write_l = write_l,
                                                 .exec = exec, .flags = flags, .priv = priv };
    mappings[num_mappings++] = map;
}

void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_mask(mem_mapping_t *map, uint32_t mask) { map->mask = mask; }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec) { map->exec = exec; }

void
mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size)
{
    map->enable = 1;
    map->base   = base;
    map->size   = size;
}

void
mem_set_access(UNUSED(uint8_t bitmap), UNUSED(int mode), uint32_t base, uint32_t size, uint16_t access)
{
    for (uint32_t i = base / GRANULE; i < ((base + size) / GRANULE); i++)
        state[i] = access;
}

void mem_write_ramb_page(UNUSED(uint32_t addr), UNUSED(uint8_t val), UNUSED(page_t *page)) { }
void mem_write_ramw_page(UNUSED(uint32_t addr), UNUSED(uint16_t val), UNUSED(page_t *page)) { }
void mem_write_raml_page(UNUSED(uint32_t addr), UNUSED(uint32_t val), UNUSED(page_t *page)) { }
void addreadlookup(UNUSED(uint32_t virt), UNUSED(uint32_t phys)) { }
void addwritelookup_remapped(UNUSED(uint32_t virt), UNUSED(uint32_t phys), UNUSED(uint32_t ram_addr)) { }

/* The flash only has to be somewhere. */
sst_t *sst_flash_create(UNUSED(const device_t *info), UNUSED(const sst_flash_cfg_t *cfg)) { return calloc(1, 1); }
void sst_flash_destroy(sst_t *dev) { free(dev); }
void sst_flash_set_write_protect(UNUSED(sst_t *dev), UNUSED(int protect)) { }
void sst_flash_write(UNUSED(sst_t *dev), UNUSED(uint32_t addr), UNUSED(uint8_t val)) { }
static uint8_t flash_read(UNUSED(uint32_t addr), UNUSED(void *priv)) { return 0xf1; }

void
sst_flash_map(sst_t *dev, mem_mapping_t *mapping, uint32_t base, uint32_t size)
{
    mem_mapping_add(mapping, base, size, flash_read, NULL, NULL, NULL, NULL, NULL, NULL,
                    MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM | MEM_MAPPING_ROMCS, dev);
}

void sst_flash_remap(UNUSED(sst_t *dev), mem_mapping_t *mapping, uint32_t base, uint32_t size) { mem_mapping_set_addr(mapping, base, size); }

static i386ex_csu_t *csu;

i386ex_csu_t *i386ex_get_csu(UNUSED(i386ex_t *dev)) { return csu; }
void i386ex_set_comclk(UNUSED(i386ex_t *dev), UNUSED(double freq)) { }
void i386ex_set_wdtout(UNUSED(i386ex_t *dev), UNUSED(void (*func)(void *priv)), UNUSED(void *priv)) { }
void i386ex_wdtout_reset(UNUSED(void *priv)) { }

void io_handler(UNUSED(uint8_t set), UNUSED(uint16_t base), UNUSED(uint16_t size),
                UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)),
                UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)),
                UNUSED(void *priv)) { }
void io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size),
                   UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)),
                   UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)),
                   UNUSED(void *priv)) { }

void machine_at_common_init_ex(UNUSED(const machine_t *model), UNUSED(uint32_t flags)) { }
uint32_t machine_get_gpio(void) { return 0; }
void machine_set_gpio(UNUSED(uint32_t val)) { }
const device_t *machine_get_kbc_device(UNUSED(int m)) { return NULL; }
const char *machine_get_flash_nvr_name(void) { return "test"; }
void nvr_at_handler(UNUSED(int set), UNUSED(uint16_t base), UNUSED(nvr_t *nvr)) { }
int nvr_load_default(UNUSED(nvr_t *nvr), UNUSED(const char *fn)) { return 0; }
void serial_set_next_inst(UNUSED(int ni)) { }
void board_led_set(UNUSED(int led), UNUSED(int on)) { }
uint8_t hd44780_bus_read(UNUSED(uint8_t e), UNUSED(int rs)) { return 0xff; }
void hd44780_bus_write(UNUSED(uint8_t e), UNUSED(int rs), UNUSED(uint8_t val)) { }
const device_t *video_card_getdevice(UNUSED(int card)) { return NULL; }

/* The mapping that answers at an address, if the board leaves it to the external
   bus or the flash. By the rules of mem_mapping_access_allowed(). */
static mem_mapping_t *
answers(uint32_t addr, int write)
{
    uint16_t access = state[addr / GRANULE];
    int      romcs  = !!(access & (write ? ACCESS_W_ROMCS : ACCESS_R_ROMCS));

    if (access & (write ? ACCESS_W_INTERNAL : ACCESS_R_INTERNAL))
        return NULL;
    for (int i = num_mappings - 1; i >= 0; i--) {
        mem_mapping_t *m = mappings[i];

        if (m->enable && !(m->flags & MEM_MAPPING_INTERNAL) &&
            (!(m->flags & MEM_MAPPING_IS_ROM) || (!!(m->flags & MEM_MAPPING_ROMCS) == romcs)) &&
            (addr >= m->base) && ((addr - m->base) < m->size))
            return m;
    }

    return NULL;
}

static int
bus_read(uint32_t addr)
{
    const mem_mapping_t *m = answers(addr, 0);

    return (m != NULL) ? m->read_b(addr, m->priv) : -1;
}

static void
bus_write(uint32_t addr, uint8_t val)
{
    const mem_mapping_t *m = answers(addr, 1);

    CHECK(m != NULL);
    if (m != NULL)
        m->write_b(addr, val, m->priv);
}

static void
chip_select(int num, uint16_t adl, uint16_t adh, uint16_t mskl, uint16_t mskh)
{
    uint16_t port = CS0ADL + (num * 8);

    i386ex_csu_writew(port + 4, 0x0000, csu);
    i386ex_csu_writew(port + 0, adl, csu);
    i386ex_csu_writew(port + 2, adh, csu);
    i386ex_csu_writew(port + 6, mskh, csu);
    i386ex_csu_writew(port + 4, mskl, csu);
}

/* As all of the boards' BIOSes have it without the SRAM: 8k at 0xD8000. */
static void
bios_cs4(void)
{
    chip_select(4, 0x8503, 0x000d, 0x1c01, 0x0000);
}

static ts3x00_t *
start(const ts3x00_model_t *model, int fitted)
{
    ts3x00_t *dev;

    num_mappings = 0;
    memset(state, 0xff, sizeof(state));
    doc_model = fitted;
    mem_size  = model->wrap ? 512 : 8192;
    csu       = i386ex_csu_init(NULL);
    dev       = ts3x00_dev_init(&ts3x00_device);
    ts3x00_board_init(dev, model, NULL);

    /* The BIOS has moved UCS# out of the way: 1 MB at 0x3400000. */
    chip_select(I386EX_CSU_UCS, 0x0507, 0x0340, 0xfc01, 0x000f);

    return dev;
}

static void
stop(ts3x00_t *dev)
{
    ts3x00_dev_close(dev);
    i386ex_csu_close(csu);
    CHECK(arrays == 0);
}

static void
wake(uint32_t base)
{
    bus_write(base + 0x1002, 0x85);
    bus_write(base + 0x1002, 0x85);
}

static const ts3x00_model_t *const models[] = { &ts3100_model, &ts3200_model, &ts3400_model };

/* The chip is where the BIOS has it, and nowhere else or earlier. */
static void
test_window(void)
{
    for (int i = 0; i < 3; i++) {
        ts3x00_t *dev = start(models[i], DOC_2000(8));

        CHECK(bus_read(0xd8000) == -1);
        bios_cs4();
        CHECK((bus_read(0xd8000) == 0x55) && (bus_read(0xd8001) == 0xaa));
        CHECK(answers(0xd8000, 0)->exec == NULL); /* or DMA would write there */
        CHECK((bus_read(0xd9000) == 0x00) && (bus_read(0xd9801) == 0x00)); /* not the boot code again */
        CHECK((bus_read(0xd7fff) == -1) && (bus_read(0xda000) == -1));
        CHECK(bus_read(0xd0000) == -1);

        /* Its registers work, for reads and writes. */
        CHECK(bus_read(0xd9000) == 0x00);
        wake(0xd8000);
        CHECK(bus_read(0xd9000) == 0x20);

        /* Neither moving nor removing the select resets it. */
        chip_select(4, 0x0503, 0x000d, 0x1c01, 0x0000);
        CHECK((bus_read(0xd1000) == 0x20) && (bus_read(0xd9000) == -1));
        CHECK(bus_read(0xd0000) == 0x55);
        chip_select(4, 0x0503, 0x000d, 0x1c00, 0x0000);
        CHECK(bus_read(0xd1000) == -1);
        bios_cs4();
        CHECK(bus_read(0xd9000) == 0x20);
        stop(dev);
    }
}

/* Selects of other sizes: the chip only has A12:0. */
static void
test_sizes(void)
{
    ts3x00_t *dev = start(&ts3200_model, DOC_2000(8));

    /* 32k, as for the SRAM. */
    chip_select(4, 0x8505, 0x000d, 0x7c01, 0x0000);
    wake(0xde000);
    for (uint32_t base = 0xd8000; base < 0xe0000; base += 0x2000) {
        CHECK((bus_read(base) == 0x55) && (bus_read(base + 0x0801) == bus_read(0xd8801)));
        CHECK(bus_read(base + 0x1000) == 0x20);
    }

    /* 4k: the half with the registers. */
    chip_select(4, 0x9503, 0x000d, 0x0c01, 0x0000);
    CHECK((bus_read(0xd8000) == -1) && (bus_read(0xd9000) == 0x20) && (bus_read(0xda000) == -1));

    /* 2k: less than a granule. */
    chip_select(4, 0x9d03, 0x000d, 0x0401, 0x0000);
    CHECK(bus_read(0xd9800) >= 0);
    chip_select(4, 0x8503, 0x000d, 0x0401, 0x0000);
    CHECK(bus_read(0xd8000) == 0x55);

    /* Twice, with A16 left out: both are the same chip. */
    chip_select(4, 0x8503, 0x000c, 0x1c01, 0x0001);
    CHECK((bus_read(0xc9000) == 0x20) && (bus_read(0xd9000) == 0x20));
    CHECK((bus_read(0xc8000) == 0x55) && (bus_read(0xd8000) == 0x55));

    /* Over the DRAM. */
    CHECK(state[0x90000 / GRANULE] == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL));
    chip_select(4, 0x0503, 0x0009, 0x1c01, 0x0000);
    CHECK((bus_read(0x90000) == 0x55) && (state[0x92000 / GRANULE] == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL)));

    /* A select for I/O is not for memory. */
    chip_select(4, 0x8403, 0x000d, 0x1c01, 0x0000);
    CHECK((bus_read(0xd8000) == -1) && (bus_read(0xc8000) == -1));
    CHECK(state[0] == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL));
    stop(dev);

    /* The small ones again, but as the first one after power on. */
    dev = start(&ts3200_model, DOC_2000(8));
    chip_select(4, 0x9503, 0x000d, 0x0c01, 0x0000);
    CHECK((bus_read(0xd9000) == 0x00) && (bus_read(0xd8000) == -1));
    stop(dev);
    dev = start(&ts3200_model, DOC_2000(8));
    chip_select(4, 0x8503, 0x000d, 0x0401, 0x0000);
    CHECK(bus_read(0xd8000) == 0x55);
    stop(dev);
}

/* Where the TS-3100's memory repeats, or its DOS-ROM is, CS4# wins. UCS# wins over CS4#. */
static void
test_priority(void)
{
    ts3x00_t *dev = start(&ts3100_model, DOC_2000(8));

    CHECK(state[0x200000 / GRANULE] == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL));
    chip_select(4, 0x0503, 0x0020, 0x1c01, 0x0000);
    CHECK((bus_read(0x200000) == 0x55) && (bus_read(0x202000) == -1));
    chip_select(4, 0x0503, 0x000e, 0x1c01, 0x0000);
    CHECK((bus_read(0xe0000) == 0x55) && (state[0xe2000 / GRANULE] == (MEM_READ_ROMCS | MEM_WRITE_EXTERNAL)));
    CHECK(state[0x200000 / GRANULE] == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL));
    chip_select(4, 0x0503, 0x0340, 0x1c01, 0x0000);
    CHECK((bus_read(0x3400000) == 0xf1) && (answers(0x3400000, 1)->read_b == flash_read) && (state[0x3400000 / GRANULE] == (MEM_READ_ROMCS | MEM_WRITE_ROMCS)));
    stop(dev);
}

/* An empty socket leaves the address to the PC/104 bus, and has no file. */
static void
test_empty(void)
{
    remove(IMAGE);
    for (int i = 0; i < 3; i++) {
        ts3x00_t *dev = start(models[i], 0);

        CHECK(dev->doc == NULL);
        bios_cs4();
        CHECK(state[0xd8000 / GRANULE] == (MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL));
        CHECK((answers(0xd8000, 0) == NULL) && (answers(0xd8000, 1) == NULL));
        chip_select(4, 0x0503, 0x0001, 0x1c01, 0x0000);
        CHECK(state[0x10000 / GRANULE] == (MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL));
        stop(dev);
    }
    CHECK(fopen(IMAGE, "rb") == NULL);
}

/* One that is for soldering. The list has none so far. */
#define TSOP_MODEL 0x7ffe

static const doc_model_t *
test_get_model(int id)
{
    static doc_model_t tsop;

    if (id != TSOP_MODEL)
        return doc_get_model(id);

    tsop         = *doc_get_model(DOC_2000(8));
    tsop.id      = TSOP_MODEL;
    tsop.package = DOC_PACKAGE_TSOP;

    return &tsop;
}

/* The socket is for DIPs: others are not offered, and not taken from a
   configuration either. */
static void
test_packages(void)
{
    static const device_config_selection_t choices[] = {
        // clang-format off
        DOC_SOCKET_MODEL_ROW("A", "a", 1, "A", 8, DIP,  2000, 1, 8mb, ANY, MASK_ROM)
        DOC_SOCKET_MODEL_ROW("B", "b", 2, "B", 8, TSOP, 2000, 1, 8mb, ANY, MASK_ROM)
        DOC_SOCKET_MODEL_ROW("C", "c", 3, "C", 8, DIP,  2000, 1, 8mb, 5_1, MASK_ROM)
        { .description = "" }
        // clang-format on
    };
    const device_config_t *cfg = ts3x00_config;
    ts3x00_t              *dev;
    int                    old = warnings;
    int                    num = 1;

    CHECK((sizeof(choices) / sizeof(choices[0])) == 3);
    CHECK((choices[0].value == 1) && (choices[1].value == 3) && !strcmp(choices[1].description, "C"));

    /* All DIPs in the list, in its order, and nothing else. */
    while (strcmp(cfg->name, "doc_model"))
        cfg++;
    for (const doc_model_t *model = doc_models; model->name != NULL; model++) {
        if (model->package == DOC_PACKAGE_DIP)
            CHECK(cfg->selection[num++].value == model->id);
    }
    CHECK((num > 1) && (cfg->selection[num].description[0] == '\0'));

    dev = start(&ts3200_model, TSOP_MODEL);
    CHECK((dev->doc == NULL) && (warnings == (old + 1)) && (fopen(IMAGE, "rb") == NULL));
    bios_cs4();
    CHECK(bus_read(0xd8000) == -1);
    stop(dev);
    warnings = old;
}

/* The settings only offer the firmware that a new chip of the model can have. */
static void
test_firmware_list(void)
{
    const device_config_t *cfg = ts3x00_config;

    while (strcmp(cfg->name, "doc_firmware"))
        cfg++;
    CHECK((cfg->type == CONFIG_BIOS) && (cfg->bios_fits == doc_socket_firmware_fits));

    for (const doc_model_t *model = doc_models; model->name != NULL; model++) {
        int num = 0;

        for (const device_config_bios_t *bios = cfg->bios; bios->files_no != 0; bios++) {
            int is_v5 = !strncmp(bios->internal_name, "v514", 4);
            int fits  = cfg->bios_fits(model->id, bios->internal_name);

            if (!strcmp(bios->internal_name, "none"))
                CHECK(fits);
            else if (model->asic == DOC_ASIC_2000_LATE)
                CHECK(fits == is_v5);
            else
                CHECK(fits || (!is_v5 && (model->oldest_version > DOC_VERSION(1, 21))));
            num += fits;
        }
        CHECK(num == ((model->asic == DOC_ASIC_2000_LATE) ? 3 : ((model->oldest_version > DOC_VERSION(1, 21)) ? 11 : 13)));
    }

    /* All, as long as there is no model. */
    for (const device_config_bios_t *bios = cfg->bios; bios->files_no != 0; bios++)
        CHECK(cfg->bios_fits(0, bios->internal_name) && cfg->bios_fits(TSOP_MODEL - 1, bios->internal_name));
}

/* Without a name, the image is a new file in the machine's directory, and from then
   on that one is used. A name without a directory is for one in there too. */
static void
test_directory(void)
{
    static const char *const names[2] = { "", "ts3x00_test_named.img" };
    static const char *const files[2] = { "ts3x00_test_dir/" IMAGE, "ts3x00_test_dir/ts3x00_test_named.img" };
    int                      old      = warnings;
    char                     whole[1024];

    CHECK((doc_socket_model_of_image("") == -1) && (doc_socket_model_of_image("nothing.img") == -1));
    CHECK(doc_socket_image_fits(DOC_2000(8), "") && doc_socket_image_fits(DOC_2000(8), "nothing.img"));
    path_mkdir("ts3x00_test_dir");
    strcpy(usr_path, "ts3x00_test_dir/");
    for (int i = 0; i < 2; i++) {
        uint8_t page[DOC_PAGE_SIZE];

        image = names[i];
        for (int j = 0; j < 2; j++) {
            ts3x00_t *dev = start(&ts3200_model, DOC_2000(8));

            CHECK(dev->doc != NULL);
            if (dev->doc != NULL) {
                CHECK(nand_load_page(dev->doc->nand, 5, page) && (page[0] == (j ? 0x3c : 0xff)));
                page[0] = 0x3c;
                CHECK(nand_store_page(dev->doc->nand, 5, page));
            }
            stop(dev);
            CHECK(plat_file_check(files[i]));
        }

        /* The settings look for it in the same place, or anywhere with a whole name. The
           firmware shows which of the two of 8 MB it is, so nothing does if it is erased. */
        CHECK(doc_socket_model_of_image(files[i] + 16) == -1);
        CHECK(doc_socket_image_fits(DOC_2000(8), files[i] + 16) && doc_socket_image_fits(DOC_MILLENNIUM(8), files[i] + 16));
        CHECK(!doc_socket_image_fits(DOC_2000(4), files[i] + 16));
        remove(files[i]);
        CHECK(doc_make(doc_get_model(DOC_2000(4)), files[i], NULL) == DOC_MAKE_OK);
        CHECK(doc_socket_model_of_image(files[i] + 16) == DOC_2000(4));
        CHECK(doc_socket_image_fits(DOC_2000(4), files[i] + 16) && !doc_socket_image_fits(DOC_2000(8), files[i] + 16));
        CHECK(doc_socket_image_fits(DOC_2000(8), files[i])); /* There is none at that place. */
        CHECK(doc_socket_model_of_image(files[i]) == -1);
        CHECK((getcwd(whole, sizeof(whole) - 64) != NULL) && (strlen(whole) < 960));
        strcat(whole, "/");
        strcat(whole, files[i]);
        CHECK(doc_socket_model_of_image(whole) == DOC_2000(4));
        CHECK(!plat_file_check(i ? names[i] : IMAGE));
        remove(files[i]);
    }
    CHECK(warnings == old);
    rmdir("ts3x00_test_dir");
    strcpy(usr_path, "./");
    image = "";
}

/* A firmware from a later version, say, does not give a new chip with another one
   that would stay. */
static void
test_unknown_firmware(void)
{
    int       old = warnings;
    ts3x00_t *dev;

    remove(IMAGE);
    firmware = "v99_386";
    opened   = NULL;
    dev      = start(&ts3200_model, DOC_2000(8));
    CHECK((dev->doc == NULL) && (opened == NULL) && (warnings == (old + 1)));
    CHECK(fopen(IMAGE, "rb") == NULL);
    stop(dev);
    firmware = "none";
}

/* The settings: empty by default, and the contents stay in the chip's file. */
static void
test_settings(void)
{
    const device_config_t *cfg    = ts3x00_config;
    ts3x00_t              *dev;
    FILE                  *fp;
    int                    fields = 0;

    /* If the firmware came first, the machine would need its files. */
    CHECK(cfg->type != CONFIG_BIOS);
    for (; cfg->type != CONFIG_END; cfg++) {
        if (!strcmp(cfg->name, "doc_model")) {
            CHECK((cfg->default_int == 0) && (cfg->type == (CONFIG_SELECTION | CONFIG_GROUP_SWITCH)));
            CHECK((cfg->selection[0].value == 0) && !strcmp(cfg->selection[0].description, "None"));
            fields++;
        } else if (!strcmp(cfg->name, "doc_firmware")) {
            CHECK(device_get_bios_file(&ts3x00_device, cfg->default_string, 0) != NULL);
            fields++;
        } else if (!strcmp(cfg->name, "doc_image")) {
            CHECK((cfg->value_of_file == doc_socket_model_of_image) && (cfg->file_fits == doc_socket_image_fits));
            fields++;
        }
    }
    CHECK(fields == 3);

    /* Without its firmware file, there is no new chip, but one that exists stays. */
    firmware = "v42_386";
    dev      = start(&ts3200_model, DOC_2000(8));
    CHECK((dev->doc != NULL) && (warnings == 0));
    stop(dev);
    remove(IMAGE);
    dev = start(&ts3200_model, DOC_2000(8));
    CHECK((opened != NULL) && !strcmp(opened, DOC_ROM_DIR "doc2000_v4.2_386.bin"));
    CHECK((dev->doc == NULL) && (warnings == 1));
    CHECK(fopen(IMAGE, "rb") == NULL);
    bios_cs4();
    CHECK(bus_read(0xd8000) == -1);
    stop(dev);
    firmware = "none";

    /* The same without the boot ROM, also for one that exists. */
    no_boot_rom = 1;
    dev         = start(&ts3200_model, DOC_2000(8));
    CHECK((dev->doc == NULL) && (warnings == 2) && (fopen(IMAGE, "rb") == NULL));
    stop(dev);
    no_boot_rom = 0;
    dev         = start(&ts3200_model, DOC_2000(8));
    CHECK((dev->doc != NULL) && (warnings == 2));
    stop(dev);
    no_boot_rom = 1;
    dev         = start(&ts3200_model, DOC_2000(8));
    CHECK((dev->doc == NULL) && (warnings == 2)); /* the same warning */
    stop(dev);
    no_boot_rom = 0;
    remove(IMAGE);

    /* A file that is not a chip's leaves the socket empty. */
    image = "ts3x00_test_bad.img";
    fp    = fopen(image, "wb");
    fputs("not a chip", fp);
    fclose(fp);
    dev = start(&ts3200_model, DOC_2000(8));
    CHECK(dev->doc == NULL);
    bios_cs4();
    CHECK(bus_read(0xd8000) == -1);
    stop(dev);
    remove(image);
    image = "";
}

int
main(void)
{
    static CPU cpu;

    cpu_s      = &cpu;
    cpu.rspeed = MHZ * 1000000;
    ram        = calloc(1, RAM_SIZE);
    rom        = calloc(1, 1048576);
    pages      = calloc(TS3X00_ADDR_SPACE / GRANULE, sizeof(page_t));
    biosmask   = 0xfffff;
    timer_init();
    TIMER_USEC = (uint64_t) MHZ << 32;

    remove(IMAGE);
    test_empty();
    test_window();
    test_sizes();
    test_priority();
    test_settings();
    test_packages();
    test_firmware_list();
    test_directory();
    test_unknown_firmware();
    remove(IMAGE);

    free(pages);
    free(rom);
    free(ram);
    if (!failures)
        puts("TS-3x00 DiskOnChip socket: all tests passed");

    return !!failures;
}
