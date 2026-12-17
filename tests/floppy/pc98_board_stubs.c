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
