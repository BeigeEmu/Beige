#include <gtest/gtest.h>

#include <cstdint>

extern "C" {
#include <beige/beige.h>
#include "cpu.h"
#include <beige/hostspeed.h>
}

namespace {

/* A host <cpu> and <gpu> times as fast as the reference. */
hostspeed_t
host(double cpu = 1.0, double gpu = 1.0)
{
    return { HOSTSPEED_REF_CPU * cpu, HOSTSPEED_REF_SSE * cpu, HOSTSPEED_REF_CPU * cpu / 10.0, HOSTSPEED_REF_GPU * gpu };
}

hostspeed_query_t
machine(int type, double mhz)
{
    hostspeed_query_t q = {};
    q.cpu_type          = type;
    q.mhz               = mhz;
    q.recompiler        = 1;
    q.processors        = 1;
    q.host_threads      = 20;
    return q;
}

hostspeed_estimate_t
run(const hostspeed_t &h, const hostspeed_query_t &q)
{
    hostspeed_estimate_t e;
    hostspeed_estimate(&h, &q, &e);
    return e;
}

void
fit(hostspeed_query_t &q, const char *name, int gpu, int type = 0)
{
    q.video[q.videos++] = { name, 1, gpu, type };
}

} // namespace

TEST(HostspeedEstimate, MatchesTheReferenceTimings)
{
    EXPECT_EQ(run(host(), machine(CPU_PENTIUM2D, 400)).light, HOSTSPEED_LIGHT_GREEN);
    EXPECT_EQ(run(host(), machine(CPU_PENTIUM2D, 433)).light, HOSTSPEED_LIGHT_GREEN);
    /* Timed: never under 110% (2026-12-19). */
    EXPECT_EQ(run(host(), machine(CPU_PENTIUM2D, 533)).light, HOSTSPEED_LIGHT_GREEN);
    EXPECT_EQ(run(host(), machine(CPU_PENTIUM3, 650)).light, HOSTSPEED_LIGHT_ORANGE);
    EXPECT_EQ(run(host(), machine(CPU_PENTIUM3, 733)).light, HOSTSPEED_LIGHT_ORANGE);
    EXPECT_EQ(run(host(), machine(CPU_PENTIUM3, 1000)).light, HOSTSPEED_LIGHT_RED);
    EXPECT_EQ(run(host(), machine(CPU_PENTIUM4, 1500)).light, HOSTSPEED_LIGHT_RED);
}

TEST(HostspeedEstimate, SseCodeKeepsAPentium3FromGreen)
{
    const auto e = run(host(), machine(CPU_PENTIUM3, 450));
    EXPECT_EQ(e.light, HOSTSPEED_LIGHT_ORANGE);
    EXPECT_EQ(e.limit, HOSTSPEED_LIMIT_SSE);
    EXPECT_EQ(run(host(2.0), machine(CPU_PENTIUM3, 450)).light, HOSTSPEED_LIGHT_GREEN);
}

TEST(HostspeedEstimate, FollowsTheHost)
{
    EXPECT_EQ(run(host(0.5), machine(CPU_PENTIUM2D, 400)).light, HOSTSPEED_LIGHT_ORANGE);
    EXPECT_EQ(run(host(0.4), machine(CPU_PENTIUM2D, 400)).light, HOSTSPEED_LIGHT_RED);
}

TEST(HostspeedEstimate, TheSlowerPartDecides)
{
    auto q = machine(CPU_PENTIUMMMX, 233);
    fit(q, "savage4_agp", 0);
    auto e = run(host(), q);
    EXPECT_EQ(e.light, HOSTSPEED_LIGHT_RED);
    EXPECT_EQ(e.limit, HOSTSPEED_LIMIT_VIDEO);
    EXPECT_TRUE(e.gpu_would_help);

    q.video[0].gpu = 1;
    e              = run(host(), q);
    EXPECT_EQ(e.light, HOSTSPEED_LIGHT_GREEN);
    EXPECT_FALSE(e.gpu_would_help);

    /* No Vulkan on the host: drawn on the CPU after all */
    e = run(host(1.0, 0.0), q);
    EXPECT_EQ(e.light, HOSTSPEED_LIGHT_RED);
    EXPECT_TRUE(e.gpu_missing);
    EXPECT_FALSE(e.gpu_would_help);
}

TEST(HostspeedEstimate, SeveralHostCoresAreNotTheGpu)
{
    auto q = machine(CPU_PENTIUMMMX, 233);
    fit(q, "savage4_agp", 2);
    auto e = run(host(), q);
    EXPECT_NEAR(e.video_margin, 1.06, 0.001);
    EXPECT_EQ(e.light, HOSTSPEED_LIGHT_ORANGE);
    EXPECT_TRUE(e.gpu_would_help);

    /* The Savage3D has no such mode: one core. */
    q.video[0].name = "savage3d_agp";
    EXPECT_NEAR(run(host(), q).video_margin, 0.47, 0.001);
}

TEST(HostspeedEstimate, TheWorstOfSeveralCards)
{
    auto q = machine(CPU_PENTIUMMMX, 233);
    fit(q, "savage4_agp", 0);
    fit(q, "voodoo", 0, 2);
    EXPECT_EQ(run(host(), q).limit_video, 0);
    std::swap(q.video[0], q.video[1]);
    EXPECT_EQ(run(host(), q).limit_video, 1);
}

TEST(HostspeedEstimate, NamesAreNotMistaken)
{
    /* The NV10 and the NV1, the Voodoo3 and the add-on Voodoo */
    auto q = machine(CPU_PENTIUMMMX, 233);
    fit(q, "nv10_geforce256_agp", 1);
    EXPECT_NEAR(run(host(), q).video_margin, 0.83, 0.001);
    q.video[0].name = "nv1";
    EXPECT_NEAR(run(host(), q).video_margin, 0.31, 0.001);
    q.video[0].name = "nv3t_agp";
    EXPECT_NEAR(run(host(), q).video_margin, 1.11, 0.001);
    q.video[0].name = "nv4_tnt_agp";
    EXPECT_NEAR(run(host(), q).video_margin, 3.24, 0.001);
    q.video[0].name = "nv5_tnt2_ultra_agp";
    EXPECT_NEAR(run(host(), q).video_margin, 3.18, 0.001);
    q.video[0].name = "i815_gfx";
    EXPECT_NEAR(run(host(), q).video_margin, 1.34, 0.001);
    q.video[0].name = "voodoo3_3k_agp";
    EXPECT_NEAR(run(host(), q).video_margin, 3.01, 0.001);
    q.video[0].name = "voodoo";
    EXPECT_NEAR(run(host(), q).video_margin, 3.20, 0.001);
}

TEST(HostspeedEstimate, UnmeasuredCards)
{
    auto q = machine(CPU_PENTIUMMMX, 233);
    fit(q, "mga_g200_agp", 1); /* its 3D (the WARP engine) is not emulated */
    auto e = run(host(), q);
    EXPECT_TRUE(e.video_unmeasured);
    EXPECT_EQ(e.light, HOSTSPEED_LIGHT_GREEN);
    q.video[0] = { "et4000w32p_pci", 0, 0, 0 }; /* a 2D card */
    e          = run(host(), q);
    EXPECT_FALSE(e.video_unmeasured);
}

TEST(HostspeedEstimate, TwoProcessors)
{
    auto q       = machine(CPU_PENTIUM2D, 400);
    q.processors = 2;
    EXPECT_EQ(run(host(), q).light, HOSTSPEED_LIGHT_GREEN);
    q.in_turns = 1;
    EXPECT_EQ(run(host(), q).light, HOSTSPEED_LIGHT_ORANGE);
    q.in_turns     = 0;
    q.host_threads = 2;
    EXPECT_EQ(run(host(), q).light, HOSTSPEED_LIGHT_ORANGE);
}

TEST(HostspeedEstimate, InterpreterAndOldProcessors)
{
    auto q       = machine(CPU_PENTIUM2D, 400);
    q.recompiler = 0;
    EXPECT_EQ(run(host(), q).light, HOSTSPEED_LIGHT_RED);
    EXPECT_EQ(run(host(), machine(CPU_8088, 4.77)).light, HOSTSPEED_LIGHT_UNKNOWN);
    EXPECT_EQ(run(hostspeed_t {}, machine(CPU_PENTIUM2D, 400)).light, HOSTSPEED_LIGHT_UNKNOWN);
}
