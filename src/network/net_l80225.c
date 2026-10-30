#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/pci.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/dma.h>
#include <beige/device.h>
#include <beige/thread.h>
#include <beige/network.h>

uint16_t
l80225_mii_readw(uint16_t *regs, uint16_t addr)
{
    switch (addr) {
        case 0x1:
            return 0x782D;
        case 0x2:
            return 0b10110;
        case 0x3:
            return 0xF830;
        case 0x5:
            return 0x41E1;
        case 0x18:
            return 0xC0;
        default:
            return regs[addr];
    }
    return 0;
}

void
l80225_mii_writew(uint16_t *regs, uint16_t addr, uint16_t val)
{
    regs[addr] = val;
}
