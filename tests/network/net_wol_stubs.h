/* Beige: what the wake-on-LAN and flow control tests of the network cards share:
 * the rest of the emulator as stubs, and the frames. Included after the driver. */
#ifndef NET_WOL_STUBS_H
#define NET_WOL_STUBS_H

static int         gpe_events;
static int         pause_quanta = -1;
static int         failures;
static int         checks;
static netcard_t   card;
netcard_conf_t     net_cards_conf[NET_CONF_MAX];
uint64_t           tsc;
uint64_t           TIMER_USEC = 1ULL << 32;
int                cpu_pci_speed;

#define CHECK(x)                                                          \
    do {                                                                  \
        checks++;                                                         \
        if (!(x)) {                                                       \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

/* clang-format off */
void acpi_gpe_event(UNUSED(int source)) { gpe_events++; }
void network_tx_pause(UNUSED(netcard_t *c), int quanta) { pause_quanta = quanta; }
void network_tx(UNUSED(netcard_t *c), UNUSED(uint8_t *buf), UNUSED(int len)) { }
void netcard_close(UNUSED(netcard_t *c)) { }
netcard_t *network_attach(UNUSED(void *drv), UNUSED(uint8_t *mac), UNUSED(NETRXCB rx), UNUSED(NETSETLINKSTATE link)) { return &card; }
void dma_bm_read(UNUSED(uint32_t addr), uint8_t *data, uint32_t size, UNUSED(int unit)) { memset(data, 0, size); }
void dma_bm_write(UNUSED(uint32_t addr), UNUSED(const uint8_t *data), UNUSED(uint32_t size), UNUSED(int unit)) { }
void pci_irq(UNUSED(uint8_t slot), UNUSED(uint8_t pci_int), UNUSED(int level), UNUSED(int set), UNUSED(uint8_t *state)) { }
void pci_add_card(UNUSED(uint8_t add_type), UNUSED(uint8_t (*read)(int func, int addr, int len, void *priv)), UNUSED(void (*write)(int func, int addr, int len, uint8_t val, void *priv)), UNUSED(void *priv), UNUSED(uint8_t *slot)) { }
static int io_mapped;
void io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv)) { io_mapped = 1; }
void io_removehandler(UNUSED(uint16_t base), UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv)) { io_mapped = 0; }
void mem_mapping_add(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size), UNUSED(uint8_t (*rb)(uint32_t, void *)), UNUSED(uint16_t (*rw)(uint32_t, void *)), UNUSED(uint32_t (*rl)(uint32_t, void *)), UNUSED(void (*wb)(uint32_t, uint8_t, void *)), UNUSED(void (*ww)(uint32_t, uint16_t, void *)), UNUSED(void (*wl)(uint32_t, uint32_t, void *)), UNUSED(uint8_t *exec), UNUSED(uint32_t flags), UNUSED(void *priv)) { }
void mem_mapping_disable(UNUSED(mem_mapping_t *m)) { }
void mem_mapping_enable(UNUSED(mem_mapping_t *m)) { }
void mem_mapping_set_addr(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size)) { }
void timer_enable(pc_timer_t *t) { t->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }
void timer_add(pc_timer_t *t, void (*callback)(void *priv), void *priv, UNUSED(int start_timer)) { memset(t, 0, sizeof(*t)); t->callback = callback; t->priv = priv; }
static int wake_armed;
void network_set_wake(UNUSED(netcard_t *c), int armed) { wake_armed = armed; }
int network_rx_put(UNUSED(netcard_t *c), UNUSED(uint8_t *buf), UNUSED(int len)) { return 1; }
void timer_stop(pc_timer_t *t) { t->flags &= ~TIMER_ENABLED; }
void timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double period)) { }
uint8_t random_generate(void) { return 0; }
int device_get_instance(void) { return 1; }
int device_get_config_int(UNUSED(const char *s)) { return 0; }
int device_get_config_mac(UNUSED(const char *s), UNUSED(int def)) { return 0x123456; }
void device_set_config_mac(UNUSED(const char *s), UNUSED(int val)) { }
void *device_add_inst_params(UNUSED(const device_t *d), UNUSED(int inst), void *params) { return (void *) (uintptr_t) ((nmc93cxx_eeprom_params_t *) params)->default_content; }
const device_t nmc93cxx_device;
const uint16_t *nmc93cxx_eeprom_data(nmc93cxx_eeprom_t *eeprom) { return (const uint16_t *) eeprom; }
void nmc93cxx_eeprom_write(UNUSED(nmc93cxx_eeprom_t *e), UNUSED(bool eecs), UNUSED(bool eesk), UNUSED(bool eedi)) { }
bool nmc93cxx_eeprom_read(UNUSED(nmc93cxx_eeprom_t *e)) { return false; }
/* clang-format on */

static uint8_t frame[256];

/* A frame of 128 bytes, its data 0, 1, 2... */
static void
make_frame(const uint8_t *da, uint16_t type)
{
    for (int i = 0; i < 256; i++)
        frame[i] = i * 7;
    memcpy(frame, da, 6);
    frame[12] = type >> 8;
    frame[13] = type & 0xff;
}

static void
make_magic(const uint8_t *da, const uint8_t *mac)
{
    make_frame(da, 0x0842);
    memset(&frame[20], 0xff, 6);
    for (int i = 0; i < 16; i++)
        memcpy(&frame[26 + (i * 6)], mac, 6);
}

static void
make_pause(uint16_t quanta)
{
    static const uint8_t da[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x01 };

    make_frame(da, 0x8808);
    frame[14] = 0;
    frame[15] = 1;
    frame[16] = quanta >> 8;
    frame[17] = quanta & 0xff;
}

static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const uint8_t other[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };

#endif /*NET_WOL_STUBS_H*/
