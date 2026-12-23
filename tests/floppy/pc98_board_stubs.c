/* What Beige's PC-98 board and DMA code call beyond upstream's: outside these floppy tests. */
#include <stdint.h>

#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/pic.h>
#include <beige/device.h>
#include <beige/pc98_sasi.h>

pic_t pic;
pic_t pic2;

void pic_write(uint16_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
void pc98_sasi_reset(pc98_sasi_t *dev) { (void) dev; }
void acpi_bus_master_request(void) { }
uint8_t pc98_sasi_data_in(pc98_sasi_t *dev) { (void) dev; return 0xff; }
uint8_t pc98_sasi_status_in(pc98_sasi_t *dev) { (void) dev; return 0xff; }
void pc98_sasi_data_out(pc98_sasi_t *dev, uint8_t val) { (void) dev; (void) val; }
void pc98_sasi_ctrl_out(pc98_sasi_t *dev, uint8_t val) { (void) dev; (void) val; }
int machine_get_config_int(char *str) { (void) str; return 0; }
