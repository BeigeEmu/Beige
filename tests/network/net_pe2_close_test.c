/* Beige: closing a Xircom Pocket Ethernet (PE1, PE2) closes its network link once.
 * The DP8390 is a device of its own, closed before the card that added it. */
#include "../../src/network/net_pe2.c"

static int        closes;
static int        adds;
static netcard_t  link_card;
static lpt_t      port;
static void      *dp8390;
netcard_conf_t    net_cards_conf[NET_CONF_MAX];

/* clang-format off */
netcard_t *network_attach(UNUSED(void *drv), UNUSED(uint8_t *mac), UNUSED(NETRXCB rx), UNUSED(NETSETLINKSTATE link)) { return &link_card; }
void netcard_close(netcard_t *card) { if (card == &link_card) closes++; }
void network_tx(UNUSED(netcard_t *c), UNUSED(uint8_t *buf), UNUSED(int len)) { }
void *lpt_attach_ex(UNUSED(int p), UNUSED(void (*wd)(uint8_t, void *)), UNUSED(void (*wc)(uint8_t, void *)), UNUSED(void (*st)(uint8_t, uint8_t, void *)), UNUSED(uint8_t (*rs)(void *)), UNUSED(uint8_t (*rc)(void *)), UNUSED(void (*ew)(uint8_t, uint8_t, void *)), UNUSED(void (*er)(uint8_t, void *)), UNUSED(void *priv)) { return &port; }
void lpt_irq(UNUSED(void *priv), UNUSED(int raise)) { }
void lpt_write_to_dat(UNUSED(void *priv), UNUSED(uint8_t val)) { }
void *log_open(UNUSED(const char *name)) { return NULL; }
void log_close(UNUSED(void *priv)) { }
void pclog(UNUSED(const char *fmt), ...) { }
uint8_t random_generate(void) { return 0; }
int device_get_config_int(UNUSED(const char *s)) { return 0; }
int device_get_config_mac(UNUSED(const char *s), UNUSED(int def)) { return 0x123456; }
void device_set_config_mac(UNUSED(const char *s), UNUSED(int val)) { }
void *device_add_inst(const device_t *dev, UNUSED(int inst)) { adds++; return dp8390 = dev->init(dev); }
/* clang-format on */

static int
check(const device_t *dev)
{
    void *card;

    closes = adds = 0;
    card   = dev->init(dev);
    if ((card == NULL) || (adds != 1)) {
        printf("%s: did not start\n", dev->name);
        return 1;
    }
    dp8390_device.close(dp8390); /* the last device added closes first */
    dev->close(card);
    printf("%s: network link closed %d times, expected 1\n", dev->name, closes);
    return closes != 1;
}

int
main(void)
{
    return (check(&pe1_device) + check(&pe2_device)) ? 1 : 0;
}
