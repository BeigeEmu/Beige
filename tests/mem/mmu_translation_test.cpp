// SPDX-License-Identifier: GPL-2.0-or-later
#include <array>
#include <cstdint>
#include <gtest/gtest.h>

extern "C" {
#include <beige/beige.h>
#include "cpu.h"
#include "x86seg_common.h"
#include <beige/mem.h>

cpu_state_t cpu_states[1]; /* cpu_state is (*cpu_cur): processor 0 here */
uint32_t cpu_features;
int is486, isibm486;
int cpu_use_exec;
void mem_debug_check_addr(uint32_t, int) { }
void (*mem_vga_window_set)(const mem_mapping_t *map); /* vid_svga.c has the emulator's */
extern int cpu_lock_active;
}

class MmuTranslationTest : public testing::TestWithParam<bool> {
protected:
    alignas(4096) std::array<uint8_t, 0x10000> memory{};
    static constexpr uint32_t linear = 0x1234;

    void SetUp() override
    {
        cpu_state = {};
        cr2 = cr4 = abrt_error = cpu_features = 0;
        cpl_override = isibm486 = 0;
        is486 = 1;
        for (size_t offset = 0; offset < memory.size(); offset += MEM_GRANULARITY_SIZE)
            _mem_exec[offset >> MEM_GRANULARITY_BITS] = memory.data() + offset;
        cr3 = GetParam() ? 0x1000 : 0x2000;
        if (GetParam()) {
            cr4 = CR4_PAE;
            entry64(0x1000) = 0x2001;
            pae_load_pdptes();
        }
        directory(0x3007);
        table(0x5007);
    }

    void TearDown() override
    {
        for (size_t offset = 0; offset < memory.size(); offset += MEM_GRANULARITY_SIZE)
            _mem_exec[offset >> MEM_GRANULARITY_BITS] = nullptr;
    }

    uint32_t &entry32(uint32_t address)
    {
        return *reinterpret_cast<uint32_t *>(memory.data() + address);
    }

    uint64_t &entry64(uint32_t address)
    {
        return *reinterpret_cast<uint64_t *>(memory.data() + address);
    }

    uint64_t directory() { return GetParam() ? entry64(0x2000) : entry32(0x2000); }
    uint64_t table() { return GetParam() ? entry64(0x3008) : entry32(0x3004); }

    void directory(uint32_t value)
    {
        if (GetParam())
            entry64(0x2000) = value;
        else
            entry32(0x2000) = value;
    }

    void table(uint32_t value)
    {
        if (GetParam())
            entry64(0x3008) = value;
        else
            entry32(0x3004) = value;
    }
};

TEST_P(MmuTranslationTest, ReadThenWriteUpdatesAccessedAndDirtyBits)
{
    EXPECT_EQ(mmutranslatereal(linear, 0), 0x5234u);
    EXPECT_EQ(directory(), 0x3027u);
    EXPECT_EQ(table(), 0x5027u);
    EXPECT_EQ(cpu_state.abrt, ABRT_NONE);
    EXPECT_EQ(mmutranslatereal(linear, 1), 0x5234u);
    EXPECT_EQ(directory(), 0x3027u);
    EXPECT_EQ(table(), 0x5067u);
    if (GetParam())
        EXPECT_EQ(entry64(0x1000), 0x2001u);
}

TEST_P(MmuTranslationTest, MissingEntryReportsWriteFault)
{
    table(0x5006);
    EXPECT_EQ(mmutranslatereal(linear, 1), UINT64_MAX);
    EXPECT_EQ(cpu_state.abrt, ABRT_PF);
    EXPECT_EQ(cr2, linear);
    EXPECT_EQ(abrt_error, 2u);
    EXPECT_EQ(table(), 0x5006u);
}

TEST_P(MmuTranslationTest, SupervisorWriteProtectionReportsProtectionFault)
{
    cr0 = WP_FLAG;
    table(0x5005);
    EXPECT_EQ(mmutranslatereal(linear, 1), UINT64_MAX);
    EXPECT_EQ(cpu_state.abrt, ABRT_PF);
    EXPECT_EQ(cr2, linear);
    EXPECT_EQ(abrt_error, 3u);
    EXPECT_EQ(table(), 0x5005u);
}

TEST_P(MmuTranslationTest, UserAccessRequiresUserDirectoryPermission)
{
    cpu_state.seg_cs.access = 0x60;
    directory(0x3003);
    EXPECT_EQ(mmutranslatereal(linear, 0), UINT64_MAX);
    EXPECT_EQ(cpu_state.abrt, ABRT_PF);
    EXPECT_EQ(cr2, linear);
    EXPECT_EQ(abrt_error, 5u);
    EXPECT_EQ(table(), 0x5007u);
}

TEST_P(MmuTranslationTest, LargePageReadAndWriteUpdateDirectory)
{
    cr4 |= CR4_PSE;
    directory(0x400087);
    EXPECT_EQ(mmutranslatereal(linear, 0), 0x401234u);
    EXPECT_EQ(directory(), 0x4000a7u);
    EXPECT_EQ(mmutranslatereal(linear, 1), 0x401234u);
    EXPECT_EQ(directory(), 0x4000e7u);
    EXPECT_EQ(cpu_state.abrt, ABRT_NONE);
}

TEST_P(MmuTranslationTest, PriorAbortDoesNotWalkOrOverwriteFaultState)
{
    cpu_state.abrt = ABRT_GPF;
    cr2 = 0xabcdef;
    abrt_error = 7;
    EXPECT_EQ(mmutranslatereal(linear, 1), UINT64_MAX);
    EXPECT_EQ(cpu_state.abrt, ABRT_GPF);
    EXPECT_EQ(cr2, 0xabcdefu);
    EXPECT_EQ(abrt_error, 7u);
    EXPECT_EQ(directory(), 0x3007u);
    EXPECT_EQ(table(), 0x5007u);
}

/* A page behind a handler: walked once, then once more after any flush. */
class HandlerPageTest : public MmuTranslationTest {
protected:
    static inline uint32_t last;
    static uint8_t read_b(uint32_t addr, void *) { last = addr; return 0x5a; }
    static uint32_t read_l(uint32_t addr, void *) { last = addr; return 0x12345678; }
    static void write_b(uint32_t addr, uint8_t, void *) { last = addr; }
    static void write_l(uint32_t addr, uint32_t, void *) { last = addr; }
    mem_mapping_t card{};

    void SetUp() override
    {
        MmuTranslationTest::SetUp();
        is_cpu_thread = 1;
        resetreadlookup();
        cr0          = 0x80000000;
        rammask      = 0xffffffff;
        card.read_b  = read_b;
        card.read_l  = read_l;
        card.write_b = write_b;
        card.write_l = write_l;
        for (uint32_t a = 0xa0000; a < 0xc0000; a += MEM_GRANULARITY_SIZE)
            read_mapping[a >> MEM_GRANULARITY_BITS] = write_mapping[a >> MEM_GRANULARITY_BITS] = &card;
        table(0xa0007);
    }

    void TearDown() override
    {
        for (uint32_t a = 0xa0000; a < 0xc0000; a += MEM_GRANULARITY_SIZE)
            read_mapping[a >> MEM_GRANULARITY_BITS] = write_mapping[a >> MEM_GRANULARITY_BITS] = nullptr;
        cr0 = 0;
        MmuTranslationTest::TearDown();
    }
};

TEST_P(HandlerPageTest, TranslationKeptUntilAFlush)
{
    EXPECT_EQ(readmembl(linear), 0x5a);
    EXPECT_EQ(last, 0xa0234u);
    table(0xb0007);
    EXPECT_EQ(readmemll(linear), 0x12345678u);
    EXPECT_EQ(last, 0xa0234u);
    flushmmucache_nopc();
    EXPECT_EQ(readmembl(linear), 0x5a);
    EXPECT_EQ(last, 0xb0234u);
}

TEST_P(HandlerPageTest, FirstWriteWalksAndSetsDirty)
{
    readmembl(linear);
    EXPECT_EQ(table() & 0x60, 0x20u);
    writememll(linear, 1);
    EXPECT_EQ(last, 0xa0234u);
    EXPECT_EQ(table() & 0x60, 0x60u);
    table(0xb0007);
    writemembl(linear, 1);
    EXPECT_EQ(last, 0xa0234u);
    EXPECT_EQ(table() & 0x60, 0u);
}

TEST_P(HandlerPageTest, SupervisorOrReadOnlyPageIsWalkedEachTime)
{
    table(0xa0003);
    readmembl(linear);
    table(0xb0003);
    readmembl(linear);
    EXPECT_EQ(last, 0xb0234u);
}

/* Each processor has its own, and one processor's flush reaches the others'. */
TEST_P(HandlerPageTest, EachProcessorKeepsItsOwn)
{
    readmembl(linear);
    table(0xb0007);
    cpu_state.pc_index = 1;
    mem_tlb_select(1);
    readmembl(linear);
    EXPECT_EQ(last, 0xb0234u);
    cpu_state.pc_index = 0;
    mem_tlb_select(0);
    readmembl(linear);
    EXPECT_EQ(last, 0xa0234u);
    cpu_state.pc_index = 1;
    mem_tlb_select(1);
    flushmmucache_nopc();
    cpu_state.pc_index = 0;
    mem_tlb_select(0);
    readmembl(linear);
    EXPECT_EQ(last, 0xb0234u);
}

#ifdef LOOKUP_HI_FIRST
/* readlookup2_hi and writelookup2_hi: the same entries without those of the
   first pages, each processor's own, made when compiled code first uses them. */
TEST_P(MmuTranslationTest, HighTablesFollowTheOthers)
{
    static std::array<uint8_t, 0x20000> own_ram{};
    static std::array<page_t, 32>       own_pages{};
    const auto                          empty = (uintptr_t) LOOKUP_INV;

    is_cpu_thread = 1;
    ram           = own_ram.data();
    pages         = own_pages.data();
    pages_sz      = own_pages.size();
    mem_atomic_init();
    resetreadlookup();
    addreadlookup(0x40000, 0x4000);
    mem_lookup_hi_start();
    EXPECT_EQ(readlookup2_hi[0x40], readlookup2[0x40]);
    EXPECT_NE(readlookup2_hi[0x40], empty);

    addreadlookup(0x3000, 0x5000);
    addreadlookup(0x41000, 0x5000);
    addwritelookup(0x3000, 0x5000);
    addwritelookup(0x41000, 0x5000);
    EXPECT_NE(readlookup2[3], empty);
    EXPECT_EQ(readlookup2_hi[3], empty);
    EXPECT_EQ(writelookup2_hi[3], empty);
    EXPECT_EQ(readlookup2_hi[0x41], readlookup2[0x41]);
    EXPECT_NE(readlookup2_hi[0x41], empty);
    EXPECT_EQ(writelookup2_hi[0x41], writelookup2[0x41]);

    cpu_state.pc_index = 1;
    mem_tlb_select(1);
    EXPECT_EQ(readlookup2_hi[0x41], empty);
    addreadlookup(0x42000, 0x6000);
    EXPECT_EQ(readlookup2_hi[0x42], readlookup2[0x42]);
    cpu_state.pc_index = 0;
    mem_tlb_select(0);
    EXPECT_EQ(readlookup2_hi[0x42], empty);
    EXPECT_NE(readlookup2_hi[0x41], empty);

    flushmmucache_nopc();
    EXPECT_EQ(readlookup2_hi[0x40], empty);
    EXPECT_EQ(readlookup2_hi[0x41], empty);
    EXPECT_EQ(writelookup2_hi[0x41], empty);
    ram   = nullptr;
    pages = nullptr;
}
#endif

/* The VGA window compiled code writes to: looked at at the second write in a
   row to the card, and gone before anything else reaches a handler. */
class VgaWindowTest : public HandlerPageTest {
protected:
    static inline int looked_at;
    static void set(const mem_mapping_t *) { looked_at++; vga_window.len = 0x10000; }
    mem_mapping_t other{};

    void SetUp() override
    {
        HandlerPageTest::SetUp();
        other = card;
        cr0   = 0;
        for (uint32_t a = 0xb0000; a < 0xc0000; a += MEM_GRANULARITY_SIZE)
            read_mapping[a >> MEM_GRANULARITY_BITS] = write_mapping[a >> MEM_GRANULARITY_BITS] = &other;
        looked_at          = 0;
        mem_vga_window_set = set;
        flushmmucache_nopc();
    }

    void TearDown() override
    {
        vga_window_drop();
        mem_vga_window_set = nullptr;
        cpu_lock_active    = 0;
        HandlerPageTest::TearDown();
    }

    void open()
    {
        writemembl(0xa0000, 1);
        EXPECT_EQ(vga_window.len, 0u);
        writememll(0xa0010, 1);
        EXPECT_EQ(vga_window.len, 0x10000u);
        EXPECT_EQ(last, 0xa0010u);
    }
};

TEST_P(VgaWindowTest, OpensAtTheSecondWriteAndStays)
{
    open();
    writemembl(0xa1234, 1);
    writemembl(0xaffff, 1);
    EXPECT_EQ(readmembl(0xa0003), 0x5a);
    EXPECT_EQ(looked_at, 1);
    EXPECT_EQ(vga_window.len, 0x10000u);
}

TEST_P(VgaWindowTest, AnotherMappingEndsIt)
{
    open();
    writemembl(0xb0000, 1);
    EXPECT_EQ(vga_window.len, 0u);
    open();
    readmemll(0xb0000);
    EXPECT_EQ(vga_window.len, 0u);
    open();
    EXPECT_EQ(looked_at, 3);
}

TEST_P(VgaWindowTest, AFlushEndsItAndForgetsTheMapping)
{
    open();
    flushmmucache_nopc();
    EXPECT_EQ(vga_window.len, 0u);
    EXPECT_EQ(vga_window.map, nullptr);
}

TEST_P(VgaWindowTest, NotForAPartOfTheWindow)
{
    write_mapping[0xac000 >> MEM_GRANULARITY_BITS] = &other;
    writemembl(0xa0000, 1);
    writemembl(0xa0000, 1);
    EXPECT_EQ(looked_at, 0);
}

TEST_P(VgaWindowTest, NotWithPagingOrSeveralProcessors)
{
    cpu_lock_active = 1;
    for (int i = 0; i < 4; i++)
        writemembl(0xa0000, 1);
    EXPECT_EQ(looked_at, 0);
    cpu_lock_active = 0;
    flushmmucache_nopc();
    cr0 = 0x80000000;
    for (int i = 0; i < 4; i++)
        writemembl(linear, 1);
    EXPECT_EQ(last, 0xa0234u);
    EXPECT_EQ(looked_at, 0);
}

INSTANTIATE_TEST_SUITE_P(PagingModes, VgaWindowTest, testing::Bool());
INSTANTIATE_TEST_SUITE_P(PagingModes, MmuTranslationTest, testing::Bool());
INSTANTIATE_TEST_SUITE_P(PagingModes, HandlerPageTest, testing::Bool());

/* The dispatcher enters a compiled block without looking again when none of its
   bytes is marked dirty. */
class CodePageStoreTest : public testing::Test {
protected:
    alignas(8) std::array<uint8_t, 0x1000> bytes{};
    std::array<uint64_t, 64> byte_dirty{};
    std::array<uint64_t, 64> byte_present{};
    page_t page{};

    void SetUp() override
    {
        cpu_state = {};
        page.mem                    = bytes.data();
        page.byte_dirty_mask        = byte_dirty.data();
        page.byte_code_present_mask = byte_present.data();
        bytes[0x48] = 0xcd; /* INT 16h, its number at 49h */
        bytes[0x49] = 0x16;
    }
};

TEST_F(CodePageStoreTest, UnchangedValueLeavesCodeClean)
{
    mem_write_ramb_page(0x49, 0x16, &page);
    mem_write_ramw_page(0x48, 0x16cd, &page);
    mem_write_raml_page(0x48, 0x000016cd, &page);
    EXPECT_EQ(page.dirty_mask, 0u);
    EXPECT_EQ(byte_dirty[1], 0u);
}

TEST_F(CodePageStoreTest, ChangedValueMarksCode)
{
    mem_write_ramb_page(0x49, 0x10, &page);
    EXPECT_EQ(bytes[0x49], 0x10);
    EXPECT_NE(page.dirty_mask, 0u);
    EXPECT_EQ(byte_dirty[1], 0x200u);
}

/* A block that writes the number of its own INT n, run with the same number a
   few times and then with another one: the compile pass must leave it marked,
   or the last run finds it clean and takes the old INT. */
TEST_F(CodePageStoreTest, UnchangedValueMarksCodeWhileCompiling)
{
    codegen_in_recompile = 1;
    mem_write_ramb_page(0x49, 0x16, &page);
    EXPECT_NE(page.dirty_mask, 0u);
    EXPECT_EQ(byte_dirty[1], 0x200u);

    page.dirty_mask = byte_dirty[1] = 0;
    mem_write_ramw_page(0x48, 0x16cd, &page);
    EXPECT_NE(page.dirty_mask, 0u);
    EXPECT_EQ(byte_dirty[1], 0x300u);

    page.dirty_mask = byte_dirty[1] = 0;
    mem_write_raml_page(0x48, 0x000016cd, &page);
    EXPECT_NE(page.dirty_mask, 0u);
    EXPECT_EQ(byte_dirty[1], 0xf00u);
    codegen_in_recompile = 0;
}
