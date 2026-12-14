#include <gtest/gtest.h>
#include "analysis/latency_tracker.hpp"
#include "analysis/burst_detector.hpp"
#include <cmath>

using namespace mda;

// A burst that lasts longer than the sliding window is still one burst. The
// detector used to re-fire whenever the window's oldest packet was evicted,
// i.e. on almost every packet of a sustained burst.
TEST(BurstDetector, SustainedBurstReportedOnce) {
    BurstDetector bd(10, 1'000'000);              // 10 pkts within 1 ms
    uint64_t t = 1'000'000'000;
    for (int i = 0; i < 5000; ++i) bd.on_packet(t + i * 1'000ULL);  // 5 ms @ 1 Mpps
    ASSERT_EQ(bd.bursts().size(), 1u);
    const auto& ev = bd.bursts()[0];
    EXPECT_EQ(ev.start_ns, t);
    EXPECT_EQ(ev.end_ns, t + 4999 * 1'000ULL);
    EXPECT_EQ(ev.packet_count, 5000u);
}

TEST(BurstDetector, SeparateBurstsAfterQuietPeriod) {
    BurstDetector bd(10, 1'000'000);
    uint64_t t = 1'000'000'000;
    for (int i = 0; i < 20; ++i) bd.on_packet(t + i * 1'000ULL);
    t += 10'000'000;                               // 10 ms of silence
    bd.on_packet(t);                               // lone packet: no burst
    t += 10'000'000;
    for (int i = 0; i < 30; ++i) bd.on_packet(t + i * 1'000ULL);
    ASSERT_EQ(bd.bursts().size(), 2u);
    EXPECT_EQ(bd.bursts()[0].packet_count, 20u);
    EXPECT_EQ(bd.bursts()[1].packet_count, 30u);
}

TEST(LatencyTracker, Empty) {
    LatencyTracker lt;
    EXPECT_EQ(lt.packet_count(), 0u);
    EXPECT_EQ(lt.iat_mean_ns(),  0.0);
    EXPECT_TRUE(lt.iats_ns().empty());
}

TEST(LatencyTracker, SinglePacket) {
    LatencyTracker lt;
    lt.on_packet(1'000'000);
    EXPECT_EQ(lt.packet_count(), 1u);
    EXPECT_TRUE(lt.iats_ns().empty()); // no IAT yet — need at least 2 packets
}

TEST(LatencyTracker, UniformIAT) {
    LatencyTracker lt;
    const uint64_t step = 10'000; // 10 us
    for (int i = 0; i < 1000; ++i)
        lt.on_packet(static_cast<uint64_t>(i) * step);
    EXPECT_NEAR(lt.iat_mean_ns(),         static_cast<double>(step), 1.0);
    EXPECT_NEAR(lt.iat_percentile(0.5),   static_cast<double>(step), 1.0);
    EXPECT_NEAR(lt.iat_percentile(1.0),   static_cast<double>(step), 1.0);
    EXPECT_NEAR(lt.iat_stddev_ns(),       0.0, 1.0);
}

TEST(LatencyTracker, MinMax) {
    LatencyTracker lt;
    lt.on_packet(0);
    lt.on_packet(1000);
    lt.on_packet(3000);  // IATs: 1000, 2000
    EXPECT_EQ(lt.iat_min_ns(), 1000.0);
    EXPECT_EQ(lt.iat_max_ns(), 2000.0);
}

TEST(LatencyTracker, MeanPacketRate) {
    LatencyTracker lt;
    // 1000 packets over 1 second (1 ms IAT)
    for (int i = 0; i < 1000; ++i)
        lt.on_packet(static_cast<uint64_t>(i) * 1'000'000);
    EXPECT_NEAR(lt.mean_packets_per_second(), 1000.0, 5.0);
}

TEST(LatencyTracker, Percentile99GTp50) {
    LatencyTracker lt;
    lt.on_packet(0);
    // 99 uniform packets then one large outlier
    for (int i = 1; i <= 99; ++i)
        lt.on_packet(static_cast<uint64_t>(i) * 1000);
    lt.on_packet(99 * 1000ULL + 1'000'000); // last IAT = 1ms vs 1us
    EXPECT_GT(lt.iat_percentile(0.99), lt.iat_percentile(0.50));
}

// Capture timestamps are not guaranteed to be monotonic (multi-queue NICs,
// merged pcaps, NTP steps). A packet stamped slightly earlier than its
// predecessor must not produce an IAT of ~1.8e19 ns via unsigned wrap-around.
TEST(LatencyTracker, OutOfOrderTimestampDoesNotWrap) {
    LatencyTracker lt;
    lt.on_packet(10'000);
    lt.on_packet(20'000);
    lt.on_packet(19'500);   // 500 ns earlier than the previous packet
    lt.on_packet(30'000);
    EXPECT_LE(lt.iat_max_ns(), 10'500.0);
    EXPECT_LT(lt.iat_mean_ns(), 1e6);
    for (uint64_t iat : lt.iats_ns()) EXPECT_LE(iat, 10'500u);
}
