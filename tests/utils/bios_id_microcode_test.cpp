/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BIOS identification: the Intel microcode updates in an image.
 */
#include <cstdint>
#include <cstring>
#include <vector>

#include <gtest/gtest.h>

extern "C" {
#include "bios_id.h"
}

namespace {

void
put32(std::vector<uint8_t> &v, size_t off, uint32_t x)
{
    for (int i = 0; i < 4; i++)
        v[off + i] = (uint8_t) (x >> (8 * i));
}

/* A 2 KB update for the processor, its checksum right unless told not to be */
void
addUpdate(std::vector<uint8_t> &v, size_t off, uint32_t signature, bool good = true)
{
    put32(v, off, 1);
    put32(v, off + 4, 0x1c);
    put32(v, off + 8, 0x02152001);
    put32(v, off + 12, signature);
    put32(v, off + 20, 1);
    put32(v, off + 24, 0x10);
    uint32_t sum = 0;
    for (size_t i = 0; i < 2048; i += 4) {
        uint32_t w;
        memcpy(&w, &v[off + i], 4);
        sum += w;
    }
    put32(v, off + 16, 0u - sum + (good ? 0 : 1));
}

std::vector<uint32_t>
signatures(const std::vector<uint8_t> &v)
{
    std::vector<uint32_t> out;
    bid_info_t           *in = bid_analyze(v.data(), (uint32_t) v.size(), 0);
    for (int i = 0; i < in->n_microcode; i++)
        out.push_back(in->microcode[i].signature);
    bid_free(in);
    return out;
}

} // namespace

TEST(BiosIdMicrocode, UpdatesOnSixteenByteBoundaries)
{
    std::vector<uint8_t> v(65536, 0);
    addUpdate(v, 0x1000, 0x686);
    addUpdate(v, 0x1800, 0x68a);
    EXPECT_EQ(signatures(v), (std::vector<uint32_t> { 0x686, 0x68a }));
}

/* Award's cpucode.exe: one after another from an odd place */
TEST(BiosIdMicrocode, UpdatesAnywhere)
{
    std::vector<uint8_t> v(65536, 0);
    addUpdate(v, 0x106e, 0x6b1);
    addUpdate(v, 0x186e, 0x6b4);
    addUpdate(v, 0x3001, 0x6a1);
    EXPECT_EQ(signatures(v), (std::vector<uint32_t> { 0x6b1, 0x6b4, 0x6a1 }));
}

TEST(BiosIdMicrocode, OffABoundaryTheChecksumMustBeRight)
{
    std::vector<uint8_t> v(65536, 0);
    addUpdate(v, 0x1000, 0x683, false);
    addUpdate(v, 0x406e, 0x6b1, false);
    EXPECT_EQ(signatures(v), (std::vector<uint32_t> { 0x683 }));
}
