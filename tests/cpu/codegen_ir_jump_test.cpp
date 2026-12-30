// SPDX-License-Identifier: GPL-2.0-or-later
// Where codegen_ir_compile() sends the jumps inside a block. A uop's
// jump_list_next is the head of the list of jumps to it, and, when it is a
// jump, its link in the list of jumps to its own destination: a jump that is
// itself jumped to uses it for both, one after the other.
#include <vector>
#include <gtest/gtest.h>
#include "codegen_ir_jump_stubs.h"

static void
CheckBlock(const std::vector<int> &dest)
{
    std::vector<jump_site_t> sites(dest.size());

    jump_test_compile(dest.data(), static_cast<int>(dest.size()), sites.data());
    for (size_t c = 0; c < dest.size(); c++) {
        if (dest[c] < 0)
            continue;
        EXPECT_EQ(sites[c].dest, dest[c]) << "jump at uop " << c;
        EXPECT_EQ(sites[c].times_set, 1) << "jump at uop " << c;
    }
}

TEST(CodegenIrJump, SeparateJumps)
{
    CheckBlock({ 2, -1, -1, 5, -1, -1 });
}

TEST(CodegenIrJump, SeveralJumpsToOneUop)
{
    CheckBlock({ 4, 4, 4, -1, -1, -1 });
}

TEST(CodegenIrJump, SeveralJumpsToTheEnd)
{
    CheckBlock({ 4, -1, 4, -1 });
}

TEST(CodegenIrJump, JumpToAJump)
{
    CheckBlock({ 2, -1, 4, -1, -1, -1 });
}

TEST(CodegenIrJump, JumpToAJumpToTheEnd)
{
    CheckBlock({ 2, -1, 4, -1 });
}

TEST(CodegenIrJump, JumpToAJumpWhoseTargetHasOthers)
{
    CheckBlock({ 6, 3, -1, 6, 6, -1, -1, -1 });
    CheckBlock({ 6, 3, -1, 6, 6, -1 });
}

TEST(CodegenIrJump, ChainOfJumps)
{
    CheckBlock({ 2, 2, 4, 4, 6, 6, -1, -1 });
}

// Every block of six uops where each is a plain uop or a jump to any later
// one or to the end: 7! = 5040.
TEST(CodegenIrJump, EverySmallBlock)
{
    const int        nr = 6;
    std::vector<int> dest(nr, -1);

    for (int n = 0; n < 5040; n++) {
        int v = n;

        for (int c = 0; c < nr; c++) {
            const int choices = nr - c + 1;
            const int pick    = v % choices;

            v /= choices;
            dest[c] = pick ? (c + pick) : -1;
        }
        CheckBlock(dest);
        ASSERT_FALSE(HasFailure()) << "block " << n;
    }
}
