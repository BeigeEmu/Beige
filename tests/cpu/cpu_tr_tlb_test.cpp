/* The TR6/TR7 TLB test registers (src/cpu/cpu_tr_tlb.c), against the 386 and
   486 Programmer's Reference Manuals, 10.6, the Cyrix 6x86 and 6x86MX data
   books, and the MediaGX's layout. */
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

    tr_tlb_flush(0);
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

TEST_F(TrTlb, MediaGxIsThe486LayoutWithoutPcdOrPwt)
{
    use(TR_TLB_GX);

    write(0x00005000 | V | ANY, 0x00abcc00, 3);
    tr7 = 0;
    ASSERT_TRUE(lookup(0x00005000 | V | ANY));
    /* TR7 11:10 reserved, 0; the LRU bits and REP as on the 486. */
    EXPECT_EQ(tr7 & 0xfffffc1c, 0x00abc000u | HT | (3u << 2));

    /* The internal pointer and pseudo-LRU of the 486. */
    use(TR_TLB_GX);
    for (int i = 0; i < 4; i++)
        write_auto(((uint32_t) i << 20) | 0x2000 | V | ANY, 0x00100000 * (uint32_t) i);
    for (int i = 0; i < 4; i++) {
        ASSERT_TRUE(lookup(((uint32_t) i << 20) | 0x2000 | V | ANY));
        EXPECT_EQ(way(), i);
    }
}

/* 6x86: CMD in TR6 2-0, A/A# at 4/3; TR7 BI 9-7, HV 5, HD 4, HB 3. */
constexpr uint32_t A_SET = 0x010, A_CLR = 0x008;
constexpr uint32_t M1_WRITE = 0, M1_LOOKUP = 1, M1_MASK = 4, M1_VSPM = 6, M1_RDMASK = 5, M1_RDPHYS = 7;
constexpr uint32_t HV = 0x20, HD = 0x10, HB = 0x08;

class TrTlb6x86 : public TrTlb {
protected:
    void SetUp() override { use(TR_TLB_6X86); }

    void cmd(uint32_t r6, uint32_t r7)
    {
        tr7 = r7;
        tr6 = r6;
        tr_tlb_command(&tr6, &tr7);
    }
    uint32_t hits() const { return tr7 & (HV | HD | HB); }
};

TEST_F(TrTlb6x86, MainTlbIsDirectMappedOnBits18To12)
{
    for (uint32_t i = 0; i < 128; i++)
        cmd((0x01000000 | (i << 12)) | V | D_SET | U_CLR | W_SET | A_CLR | M1_WRITE, 0x20000000 | (i << 12) | 0x800);

    for (uint32_t i = 0; i < 128; i++) {
        cmd((0x01000000 | (i << 12)) | M1_LOOKUP, 0);
        ASSERT_EQ(hits(), HD) << i;
        EXPECT_EQ(tr7 & 0xfffffc00, 0x20000000 | (i << 12) | 0x800);
        /* The attributes come back as pairs. */
        EXPECT_EQ(tr6 & 0x7f8, D_SET | U_CLR | W_SET | A_CLR);
    }

    /* Same index, another page: a miss. */
    cmd(0x02000000 | M1_LOOKUP, 0xffffffff);
    EXPECT_EQ(hits(), 0u);
}

TEST_F(TrTlb6x86, LookupIgnoresTheAttributePairs)
{
    cmd(0x00403000 | V | D_SET | U_SET | W_SET | A_SET | M1_WRITE, 0x00123000);
    cmd(0x00403000 | D_CLR | U_CLR | W_CLR | A_CLR | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), HD);
    EXPECT_EQ(tr6 & 0x7f8, D_SET | U_SET | W_SET | A_SET);
}

TEST_F(TrTlb6x86, ReplacedMainEntriesGoToTheVictimTlb)
{
    cmd(0x00005000 | V | ANY | M1_WRITE, 0x00aaa000);
    cmd(0x00085000 | V | ANY | M1_WRITE, 0x00bbb000); /* same index 0x05 */

    cmd(0x00085000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), HD);
    EXPECT_EQ(tr7 & 0xfffff000, 0x00bbb000u);

    cmd(0x00005000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), HV);
    EXPECT_EQ(tr7 & 0xfffff000, 0x00aaa000u);
    EXPECT_EQ((tr7 >> 7) & 7, 0u); /* BI: the victim cell */
}

TEST_F(TrTlb6x86, VspmCellsMaskTheCompareAndReadBack)
{
    /* Cell 2: a 1 MB page at 0x00400000 (mask 0x000ff000). */
    cmd(A_SET | M1_MASK, 0x000ff000 | (2u << 7));
    cmd(0x00400000 | V | D_SET | U_SET | W_CLR | A_SET | M1_VSPM, 0x08000000 | 0x400 | (2u << 7));

    cmd(0x004ab000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), HB);
    EXPECT_EQ((tr7 >> 7) & 7, 2u);
    EXPECT_EQ(tr7 & 0xfffffc00, 0x08000400u);

    cmd(0x00500000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), 0u);

    cmd(M1_RDMASK, 2u << 7);
    EXPECT_EQ(tr7 & 0xfffff000, 0x000ff000u);
    EXPECT_EQ(tr6, 0x00400000u | V | D_SET | U_SET | W_CLR | A_SET | M1_RDMASK);

    cmd(M1_RDPHYS, 2u << 7);
    EXPECT_EQ(tr7 & 0xfffffc00, 0x08000400u);
}

TEST_F(TrTlb6x86, SeveralMatchesReportOnlyTheHitBits)
{
    cmd(0x00007000 | V | ANY | M1_WRITE, 0x00111000);
    cmd(0x000fe000 | M1_MASK, 0x000ff000); /* cell 0, mask covers 0x00007000 */
    cmd(0x00000000 | V | ANY | M1_VSPM, 0x00222000);

    cmd(0x00007000 | M1_LOOKUP, 0xabcde000);
    EXPECT_EQ(hits(), HD | HB);
    EXPECT_EQ(tr7 & 0xfffff000, 0xabcde000u); /* untouched */
}

TEST_F(TrTlb6x86, Cr3FlushesMainAndVictimButNotTheVspm)
{
    cmd(0x00005000 | V | ANY | M1_WRITE, 0x00aaa000);
    cmd(0x00085000 | V | ANY | M1_WRITE, 0x00bbb000);
    cmd(M1_MASK, 0x0ffff000 | (1u << 7));
    cmd(0x40000000 | V | ANY | M1_VSPM, 0x01000000 | (1u << 7));

    tr_tlb_flush(0);

    cmd(0x00005000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), 0u);
    cmd(0x00085000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), 0u);
    cmd(0x40123000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), HB);
}

TEST_F(TrTlb6x86, InvlpgDropsMainAndVictimEntriesOfItsPage)
{
    cmd(0x00005000 | V | ANY | M1_WRITE, 0x00aaa000);
    cmd(0x00085000 | V | ANY | M1_WRITE, 0x00bbb000);
    cmd(0x00006000 | V | ANY | M1_WRITE, 0x00ccc000);

    tr_tlb_invlpg(0x00005123);
    tr_tlb_invlpg(0x00085fff);

    cmd(0x00005000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), 0u);
    cmd(0x00085000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), 0u);
    cmd(0x00006000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), HD);
}

/* 6x86MX: TR6 V 11, D 10, PG 9, U 8, W 6, A 4, CMD 2-0; TR7 SET 9-7, H1 5,
   H2 4, HSET 2-0. */
constexpr uint32_t MX_D = 0x400, MX_PG = 0x200, MX_U = 0x100, MX_W = 0x040, MX_A = 0x010;
constexpr uint32_t MX_WR_L1 = 0, MX_WR_L2 = 1, MX_RD_L1 = 2, MX_RD_L2 = 3, MX_RD_L1Y = 6, MX_RD_L2Y = 7;
constexpr uint32_t H1 = 0x20, H2 = 0x10;

class TrTlb6x86mx : public TrTlb6x86 {
protected:
    void SetUp() override { use(TR_TLB_6X86MX); }
};

TEST_F(TrTlb6x86mx, L1IsDirectMappedOnBits15To12)
{
    for (uint32_t i = 0; i < 16; i++)
        cmd((0x00300000 | (i << 12)) | V | MX_D | MX_U | MX_A | MX_WR_L1, 0x05000000 | (i << 12) | 0x400);

    for (uint32_t i = 0; i < 16; i++) {
        cmd((0x00300000 | (i << 12)) | MX_RD_L1, 0);
        EXPECT_EQ(tr7 & H1, H1) << i;
        EXPECT_EQ(tr6, (0x00300000 | (i << 12)) | V | MX_D | MX_U | MX_A | MX_RD_L1);
        EXPECT_EQ(tr7 & 0xfffffc00, 0x05000000 | (i << 12) | 0x400);
    }

    /* Another page on the same entry: no H1, but the entry is read. */
    cmd(0x00410000 | MX_RD_L1Y, 0);
    EXPECT_EQ(tr7 & H1, 0u);
    EXPECT_EQ(tr6 & 0xfffff000, 0x00300000u);
}

TEST_F(TrTlb6x86mx, L2IsSixWaysOf64SetsChosenBySet)
{
    for (uint32_t w = 0; w < 6; w++)
        for (uint32_t i = 0; i < 64; i++)
            cmd(((w << 24) | (i << 12)) | V | MX_PG | MX_W | MX_WR_L2, 0x10000000 | (w << 20) | (i << 12) | (w << 7));

    for (uint32_t w = 0; w < 6; w++)
        for (uint32_t i = 0; i < 64; i++) {
            /* Read the entry of SET w, asking for way 5's page. */
            cmd(((5u << 24) | (i << 12)) | MX_RD_L2, w << 7);
            EXPECT_EQ(tr7 & (H2 | 7), H2 | 5u);
            EXPECT_EQ(tr6, ((w << 24) | (i << 12)) | V | MX_PG | MX_W | MX_RD_L2);
            EXPECT_EQ(tr7 & 0xfffffc00, 0x10000000 | (w << 20) | (i << 12));
            EXPECT_EQ((tr7 >> 7) & 7, w);
        }

    cmd((7u << 24) | MX_RD_L2Y, 0);
    EXPECT_EQ(tr7 & H2, 0u);
}

TEST_F(TrTlb6x86mx, Cr3AndInvlpgFlushBothLevels)
{
    cmd(0x00001000 | V | MX_WR_L1, 0x00aaa000);
    cmd(0x00001000 | V | MX_WR_L2, 0x00aaa000 | (3u << 7));
    cmd(0x00002000 | V | MX_WR_L1, 0x00bbb000);
    cmd(0x00002000 | V | MX_WR_L2, 0x00bbb000 | (4u << 7));

    tr_tlb_invlpg(0x00001000);
    cmd(0x00001000 | MX_RD_L1, 0);
    EXPECT_EQ(tr7 & H1, 0u);
    EXPECT_EQ(tr6 & V, 0u);
    cmd(0x00001000 | MX_RD_L2, 3u << 7);
    EXPECT_EQ(tr7 & H2, 0u);
    cmd(0x00002000 | MX_RD_L2, 4u << 7);
    EXPECT_EQ(tr7 & (H2 | 7), H2 | 4u);

    tr_tlb_flush(0);
    cmd(0x00002000 | MX_RD_L1, 0);
    EXPECT_EQ(tr7 & H1, 0u);
    cmd(0x00002000 | MX_RD_L2, 4u << 7);
    EXPECT_EQ(tr7 & H2, 0u);
}

/* "Global pages are not flushed from TLB on a task switch or write to CR3",
   with CR4's PGE set; INVLPG drops them all the same. */
TEST_F(TrTlb6x86mx, GlobalPagesSurviveCr3LoadsWithPge)
{
    auto fill = [&] {
        cmd(0x00001000 | V | MX_PG | MX_WR_L1, 0x00aaa000);
        cmd(0x00002000 | V | MX_WR_L1, 0x00bbb000);
        cmd(0x00001000 | V | MX_PG | MX_WR_L2, 0x00aaa000 | (1u << 7));
        cmd(0x00002000 | V | MX_WR_L2, 0x00bbb000 | (2u << 7));
    };
    auto hit = [&](uint32_t page) {
        cmd(page | MX_RD_L1, 0);
        const uint32_t h1 = tr7 & H1;
        cmd(page | MX_RD_L2, 0);
        return h1 | (tr7 & H2);
    };

    fill();
    tr_tlb_flush(1);
    EXPECT_EQ(hit(0x1000), H1 | H2);
    EXPECT_EQ(hit(0x2000), 0u);
    tr_tlb_invlpg(0x1000);
    EXPECT_EQ(hit(0x1000), 0u);

    fill();
    tr_tlb_flush(0);
    EXPECT_EQ(hit(0x1000), 0u);
    EXPECT_EQ(hit(0x2000), 0u);
}

/* No other layout has a global bit (6x86 and 486: bit 9 is D#). */
TEST_F(TrTlb6x86, PgeKeepsNothing)
{
    cmd(0x00005000 | V | ANY | M1_WRITE, 0x00aaa000);
    tr_tlb_flush(1);
    cmd(0x00005000 | M1_LOOKUP, 0);
    EXPECT_EQ(hits(), 0u);
}

} // namespace
