/* The TR6/TR7 TLB test registers (src/cpu/cpu_tr_tlb.c), against the 386 and
   486 Programmer's Reference Manuals, 10.6. */
#include <gtest/gtest.h>

#include <cstdint>

#include "cpu_tr_tlb.h"

namespace {

/* TR6 attribute pairs: bit = the true bit, bit - 1 its complement. */
constexpr uint32_t V      = 0x800;
constexpr uint32_t D_SET  = 0x400, D_CLR = 0x200, D_ANY = 0x600;
constexpr uint32_t U_SET  = 0x100, U_CLR = 0x080, U_ANY = 0x180;
constexpr uint32_t W_SET  = 0x040, W_CLR = 0x020, W_ANY = 0x060;
constexpr uint32_t ANY    = D_ANY | U_ANY | W_ANY;
constexpr uint32_t LOOKUP = 1;
constexpr uint32_t HT     = 0x10; /* PL on the 486 */

class TrTlb : public ::testing::Test {
protected:
    uint32_t tr6 = 0, tr7 = 0;

    void SetUp() override { use(TR_TLB_486); }
    void TearDown() override { tr_tlb_kind = TR_TLB_NONE; }

    void use(int kind)
    {
        tr_tlb_kind = kind;
        tr_tlb_reset();
    }

    /* A write with PL/HT set: REP chooses the way. */
    void write(uint32_t lin_attr, uint32_t data, int way)
    {
        tr7 = data | HT | ((uint32_t) way << 2);
        tr6 = lin_attr;
        tr_tlb_command(&tr6, &tr7);
    }

    /* A 486 write with PL clear: the internal pointer chooses. */
    void write_auto(uint32_t lin_attr, uint32_t data)
    {
        tr7 = data;
        tr6 = lin_attr;
        tr_tlb_command(&tr6, &tr7);
    }

    bool lookup(uint32_t lin_attr)
    {
        tr6 = lin_attr | LOOKUP;
        tr_tlb_command(&tr6, &tr7);
        return (tr7 & HT) != 0;
    }

    int way() const { return (tr7 >> 2) & 3; }
    int lru() const { return (tr7 >> 7) & 7; }
};

TEST_F(TrTlb, AllSetsAndWaysRetainIndependentTranslations)
{
    for (uint32_t set = 0; set < 8; set++)
        for (int w = 0; w < 4; w++)
            write(((uint32_t) w << 20) | (set << 12) | V | D_SET | U_SET | W_SET,
                  0x10000000 | ((uint32_t) w << 24) | (set << 12) | ((w & 1) ? 0x800 : 0x400), w);

    for (uint32_t set = 0; set < 8; set++)
        for (int w = 0; w < 4; w++) {
            ASSERT_TRUE(lookup(((uint32_t) w << 20) | (set << 12) | V | ANY)) << set << "/" << w;
            EXPECT_EQ(way(), w);
            /* The physical address, PCD and PWT come back. */
            EXPECT_EQ(tr7 & 0xfffffc00, 0x10000000 | ((uint32_t) w << 24) | (set << 12) | ((w & 1) ? 0x800u : 0x400u));
        }
}

TEST_F(TrTlb, ProtectionPairsMatchForceHitAndForceMiss)
{
    write(0x00403000 | V | D_SET | W_SET, 0x00123000, 1); /* D=1, U=0, W=1 */

    EXPECT_TRUE(lookup(0x00403000 | V | D_SET | U_CLR | W_SET));
    EXPECT_TRUE(lookup(0x00403000 | V | ANY));
    EXPECT_FALSE(lookup(0x00403000 | V | D_CLR | U_ANY | W_ANY));
    EXPECT_FALSE(lookup(0x00403000 | V | D_ANY | U_SET | W_ANY));
    EXPECT_FALSE(lookup(0x00403000 | V | D_ANY | U_ANY | W_CLR));
    /* 00 matches nothing on the 486. */
    EXPECT_FALSE(lookup(0x00403000 | V | U_ANY | W_ANY));
}

TEST_F(TrTlb, HitReportsTheEntrysAttributesInTr6)
{
    write(0x00403000 | V | D_SET | W_SET, 0x00123000, 1);

    ASSERT_TRUE(lookup(0x00403000 | V | ANY));
    EXPECT_EQ(tr6 & 0x7e0, D_SET | U_CLR | W_SET);
    EXPECT_EQ(tr6 & 0xfffff801, 0x00403000u | V | LOOKUP);
}

TEST_F(TrTlb, ValidBitAndLinearTagMustMatch)
{
    write(0x12345000 | V | ANY, 0x00abc000, 0);
    write(0x22345000 | ANY, 0x00def000, 1); /* V clear */

    EXPECT_TRUE(lookup(0x12345000 | V | ANY));
    EXPECT_FALSE(lookup(0x12345000 | ANY));
    EXPECT_FALSE(lookup(0x12355000 | V | ANY)); /* bit 16 differs, same set */
    /* V compares as an address bit: an invalid entry answers a V=0 lookup. */
    ASSERT_TRUE(lookup(0x22345000 | ANY));
    EXPECT_EQ(tr7 & 0xfffff000, 0x00def000u);
}

TEST_F(TrTlb, DuplicateMatchesMiss)
{
    write(0x00007000 | V | ANY, 0x00111000, 0);
    write(0x00007000 | V | ANY, 0x00222000, 2);

    EXPECT_FALSE(lookup(0x00007000 | V | ANY));
}

TEST_F(TrTlb, InternalPointerFillsInvalidWaysThenFollowsPseudoLru)
{
    for (uint32_t i = 0; i < 4; i++) {
        write_auto((i << 20) | V | ANY, 0x00100000 * (i + 1));
        ASSERT_TRUE(lookup((i << 20) | V | ANY));
        EXPECT_EQ(way(), (int) i);
    }
    /* Last used 3 (looked up last): ways 0/1 hold the least recently used,
       0 used before 1. A lookup reports the bits from before it. */
    ASSERT_TRUE(lookup(0x00000000 | V | ANY));
    EXPECT_EQ(way(), 0);
    EXPECT_EQ(lru(), 0); /* B0 = 0 (2/3 last), B1 = 0, B2 = 0 (3 last of 2/3) */
    /* Way 0 just used: B0 = 1, B1 = 1, so 2/3 are older and B2 = 0 picks 2. */
    write_auto(0x00400000 | V | ANY, 0x00900000);
    ASSERT_TRUE(lookup(0x00400000 | V | ANY));
    EXPECT_EQ(way(), 2);
}

TEST_F(TrTlb, MissClearsPlAndReportsTheSetsLru)
{
    write(0x00001000 | V | ANY, 0x00100000, 1);
    tr7 = 0xffffffff;
    EXPECT_FALSE(lookup(0x00801000 | V | ANY));
    EXPECT_EQ(tr7 & HT, 0u);
    EXPECT_EQ(lru(), 1); /* way 1 last: B0 = 1, B1 = 0 */
}

TEST_F(TrTlb, Cr3LoadClearsEveryValidBit)
{
    for (int w = 0; w < 4; w++)
        write(((uint32_t) w << 16) | 0x5000 | V | ANY, 0x00100000, w);

    tr_tlb_flush();
    for (int w = 0; w < 4; w++) {
        EXPECT_FALSE(lookup(((uint32_t) w << 16) | 0x5000 | V | ANY));
        EXPECT_TRUE(lookup(((uint32_t) w << 16) | 0x5000 | ANY));
    }
}

TEST_F(TrTlb, InvlpgDropsOnlyItsPage)
{
    write(0x00105000 | V | ANY, 0x00100000, 0);
    write(0x00205000 | V | ANY, 0x00200000, 1);

    tr_tlb_invlpg(0x00105abc);
    EXPECT_FALSE(lookup(0x00105000 | V | ANY));
    EXPECT_TRUE(lookup(0x00205000 | V | ANY));
}

/* The alternating patterns a BIOS's POST TLB test writes and reads back. */
TEST_F(TrTlb, AlternatingPatternsReadBack)
{
    const uint32_t pats[] = { 0xaaaaa000, 0x55555000 };

    for (uint32_t pat : pats) {
        for (uint32_t set = 0; set < 8; set++)
            for (int w = 0; w < 4; w++)
                write((0x00100000 + ((uint32_t) w << 24) + (set << 12)) | V | D_SET | U_CLR | W_SET, pat, w);
        for (uint32_t set = 0; set < 8; set++)
            for (int w = 0; w < 4; w++) {
                const uint32_t lin = 0x00100000 + ((uint32_t) w << 24) + (set << 12);
                ASSERT_TRUE(lookup(lin | V | D_SET | U_CLR | W_SET));
                EXPECT_EQ(tr7 & 0xfffff01c, pat | HT | ((uint32_t) w << 2));
                EXPECT_EQ(tr6, lin | V | D_SET | U_CLR | W_SET | LOOKUP);
            }
    }
}

TEST_F(TrTlb, The386LayoutHasNoLruPcdOrPwt)
{
    use(TR_TLB_386);

    write(0x00003000 | V | ANY, 0x00abcc00, 2); /* PCD/PWT positions given */
    tr7 = 0;
    ASSERT_TRUE(lookup(0x00003000 | V | ANY));
    EXPECT_EQ(tr7, 0x00abc000u | HT | (2u << 2));

    /* A miss clears HT; nothing else is defined, and nothing reports LRU. */
    tr7 = 0xffffffff;
    EXPECT_FALSE(lookup(0x00013000 | V | ANY));
    EXPECT_EQ(tr7, 0xffffffefu);
}

TEST_F(TrTlb, NoModelLeavesTheRegistersAlone)
{
    use(TR_TLB_NONE);
    write(0x00003000 | V | ANY, 0x00abc000, 1);
    tr6 = 0x00003000 | V | ANY | LOOKUP;
    tr7 = 0x12345678;
    tr_tlb_command(&tr6, &tr7);
    EXPECT_EQ(tr7, 0x12345678u);
    EXPECT_EQ(tr6, 0x00003000u | V | ANY | LOOKUP);
}

} // namespace
