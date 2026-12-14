#include <gtest/gtest.h>
#include "analysis/gap_detector.hpp"

using namespace mda;

TEST(GapDetector, NoGapSequential) {
    GapDetector gd;
    for (uint32_t i = 1; i <= 100; ++i)
        EXPECT_FALSE(gd.on_packet(i, i * 1000).has_value()) << "seq=" << i;
    EXPECT_EQ(gd.total_gaps(), 0u);
    EXPECT_EQ(gd.total_missing_msgs(), 0u);
}

TEST(GapDetector, SingleGap) {
    GapDetector gd;
    gd.on_packet(1, 1000);
    gd.on_packet(2, 2000);
    auto ev = gd.on_packet(5, 5000); // missed seq 3 and 4
    ASSERT_TRUE(ev.has_value());
    EXPECT_EQ(ev->expected_seq, 3u);
    EXPECT_EQ(ev->received_seq, 5u);
    EXPECT_EQ(ev->gap_size,     2u);
    EXPECT_EQ(gd.total_gaps(),         1u);
    EXPECT_EQ(gd.total_missing_msgs(), 2u);
}

TEST(GapDetector, DuplicateIgnored) {
    GapDetector gd;
    gd.on_packet(1, 1000);
    gd.on_packet(2, 2000);
    auto ev = gd.on_packet(2, 2000); // duplicate — must be silently ignored
    EXPECT_FALSE(ev.has_value());
    EXPECT_EQ(gd.total_gaps(), 0u);
}

TEST(GapDetector, OldSeqIgnored) {
    GapDetector gd;
    gd.on_packet(10, 10000);
    gd.on_packet(11, 11000);
    auto ev = gd.on_packet(5, 5000); // old — must not generate a gap
    EXPECT_FALSE(ev.has_value());
    EXPECT_EQ(gd.total_gaps(), 0u);
}

TEST(GapDetector, MultipleGaps) {
    GapDetector gd;
    gd.on_packet(1, 1000);
    gd.on_packet(3, 3000);   // expected=2, got=3 → gap=1; next_expected=4
    gd.on_packet(10, 10000); // expected=4, got=10 → gap=6; next_expected=11
    EXPECT_EQ(gd.total_gaps(),         2u);
    EXPECT_EQ(gd.total_missing_msgs(), 7u); // 1+6 = 7
}

TEST(GapDetector, GapRate) {
    GapDetector gd;
    gd.on_packet(1, 1000);
    gd.on_packet(2, 2000);
    gd.on_packet(4, 4000); // 1 gap out of 3 packets received
    EXPECT_NEAR(gd.gap_rate(), 1.0 / 3.0, 1e-9);
}

TEST(GapDetector, ZeroGapRateEmpty) {
    GapDetector gd;
    EXPECT_EQ(gd.gap_rate(), 0.0);
}

TEST(GapDetector, FirstPacketSetsExpectation) {
    GapDetector gd;
    // Start at seq 100 — should be fine
    gd.on_packet(100, 1000);
    auto ev = gd.on_packet(101, 2000);
    EXPECT_FALSE(ev.has_value());
    EXPECT_EQ(gd.total_gaps(), 0u);
}

// ----------------------- MoldUDP64 / ITCH sequencing -------------------------

#include "decode/feed/itch_lite.hpp"
#include <vector>

namespace {

void put_be(std::vector<uint8_t>& v, uint64_t x, int n) {
    for (int i = n - 1; i >= 0; --i) v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}

// Append one length-prefixed ITCH message of the given type and size.
void add_msg(std::vector<uint8_t>& dgram, char type, size_t len) {
    put_be(dgram, len, 2);
    std::vector<uint8_t> body(len, 0);
    body[0] = static_cast<uint8_t>(type);
    if (type == 'A') body[19] = 'B';  // side
    dgram.insert(dgram.end(), body.begin(), body.end());
}

std::vector<uint8_t> mold_header(uint64_t seq, uint16_t count) {
    std::vector<uint8_t> d(10, ' ');
    put_be(d, seq, 8);
    put_be(d, count, 2);
    return d;
}

} // namespace

// A real TotalView-ITCH stream interleaves many message types this decoder
// does not turn into book events (X cancel, C executed-with-price, F add with
// MPID, S, R, ...). They still consume MoldUDP64 sequence numbers, so skipping
// them must not look like packet loss.
TEST(GapDetector, ItchUnsupportedMessageTypesAreNotGaps) {
    auto d = mold_header(100, 4);
    add_msg(d, 'A', 36);   // seq 100
    add_msg(d, 'X', 23);   // seq 101 — Order Cancel, not decoded
    add_msg(d, 'F', 40);   // seq 102 — Add Order w/ MPID, not decoded
    add_msg(d, 'D', 19);   // seq 103

    auto msgs = parse_mold_udp64({d.data(), d.size()});
    GapDetector gd;
    for (const auto& m : msgs) gd.on_packet(m.seq_num, 1000);

    // Next datagram continues at 104 — nothing was lost on the wire.
    auto d2 = mold_header(104, 1);
    add_msg(d2, 'A', 36);
    for (const auto& m : parse_mold_udp64({d2.data(), d2.size()}))
        gd.on_packet(m.seq_num, 2000);

    EXPECT_EQ(gd.total_gaps(), 0u);
    EXPECT_EQ(gd.total_missing_msgs(), 0u);
}

TEST(GapDetector, ItchRealLossStillDetected) {
    auto d = mold_header(100, 2);
    add_msg(d, 'A', 36);   // 100
    add_msg(d, 'X', 23);   // 101
    GapDetector gd;
    for (const auto& m : parse_mold_udp64({d.data(), d.size()}))
        gd.on_packet(m.seq_num, 1000);

    auto d2 = mold_header(105, 1);   // 102..104 dropped
    add_msg(d2, 'A', 36);
    for (const auto& m : parse_mold_udp64({d2.data(), d2.size()}))
        gd.on_packet(m.seq_num, 2000);

    EXPECT_EQ(gd.total_gaps(), 1u);
    EXPECT_EQ(gd.total_missing_msgs(), 3u);
}
