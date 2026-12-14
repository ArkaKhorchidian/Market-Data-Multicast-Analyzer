#include <gtest/gtest.h>
#include "decode/ethernet.hpp"
#include "decode/ip.hpp"
#include "decode/udp.hpp"
#include <array>
#include <arpa/inet.h>

using namespace mda;

// Build a minimal Ethernet II + IPv4 + UDP packet (42 bytes, no payload)
// dst_ip = 224.1.1.1 (multicast), dst_port = 9000, protocol = UDP
static std::array<uint8_t, 42> make_udp_pkt(uint16_t dst_port = 9000,
                                              uint8_t  protocol = 0x11) {
    std::array<uint8_t, 42> p{};

    // Ethernet (14 bytes)
    for (int i = 0; i < 6; ++i) p[i] = 0xff;          // dst mac
    p[6]=0x00; p[7]=0x11; p[8]=0x22; p[9]=0x33; p[10]=0x44; p[11]=0x55; // src
    p[12] = 0x08; p[13] = 0x00;                        // ethertype IPv4

    // IPv4 (20 bytes, offset 14)
    p[14] = 0x45;                                       // version=4, IHL=5
    // total_length = 28 (20 IP + 8 UDP) in big-endian
    p[16] = 0x00; p[17] = 0x1c;                        // 28 in big-endian
    p[22] = 64;                                         // TTL
    p[23] = protocol;                                   // protocol
    // src 10.0.0.1
    p[26]=10; p[27]=0; p[28]=0; p[29]=1;
    // dst 224.1.1.1
    p[30]=224; p[31]=1; p[32]=1; p[33]=1;

    // UDP (8 bytes, offset 34)
    // Store fields in big-endian (network byte order) directly from host values.
    // Do NOT use htons() here — shift the raw host value to produce big-endian bytes.
    uint16_t sp_val = 12345, dp_val = dst_port, ul_val = 8;
    p[34] = (sp_val >> 8) & 0xff; p[35] = sp_val & 0xff;
    p[36] = (dp_val >> 8) & 0xff; p[37] = dp_val & 0xff;
    p[38] = (ul_val >> 8) & 0xff; p[39] = ul_val & 0xff;

    return p;
}

// ----------------------------- Ethernet tests --------------------------------

TEST(Ethernet, ValidIPv4) {
    auto pkt = make_udp_pkt();
    auto sp  = std::span<const uint8_t>(pkt.data(), pkt.size());
    ASSERT_NE(parse_ethernet(sp), nullptr);
    EXPECT_EQ(ntohs(parse_ethernet(sp)->ethertype), 0x0800u);
}

TEST(Ethernet, TooShort) {
    std::array<uint8_t, 10> buf{};
    EXPECT_EQ(parse_ethernet({buf.data(), buf.size()}), nullptr);
}

TEST(Ethernet, WrongEthertype_IPv6) {
    auto pkt = make_udp_pkt();
    pkt[12] = 0x86; pkt[13] = 0xDD; // IPv6
    EXPECT_EQ(parse_ethernet({pkt.data(), pkt.size()}), nullptr);
}

TEST(Ethernet, WrongEthertype_VLAN) {
    auto pkt = make_udp_pkt();
    pkt[12] = 0x81; pkt[13] = 0x00; // 802.1Q
    EXPECT_EQ(parse_ethernet({pkt.data(), pkt.size()}), nullptr);
}

// ------------------------------ IP tests -------------------------------------

TEST(IPv4, ValidUDPMulticast) {
    auto pkt = make_udp_pkt();
    auto sp  = std::span<const uint8_t>(pkt.data() + 14, pkt.size() - 14);
    const IPv4Header* ip = parse_ipv4(sp);
    ASSERT_NE(ip, nullptr);
    EXPECT_EQ(ip_version(*ip),    4u);
    EXPECT_TRUE(is_udp(*ip));
    EXPECT_TRUE(is_multicast_dst(*ip));
    EXPECT_EQ(ip_ihl_bytes(*ip), 20u);
}

TEST(IPv4, ByteOrderDstIP) {
    // dst_ip bytes [30..33] = 224.1.1.1 — first octet in host order should be 224
    auto pkt = make_udp_pkt();
    auto sp  = std::span<const uint8_t>(pkt.data() + 14, pkt.size() - 14);
    const IPv4Header* ip = parse_ipv4(sp);
    ASSERT_NE(ip, nullptr);
    EXPECT_EQ((ntohl(ip->dst_ip) >> 24) & 0xFF, 224u);
}

TEST(IPv4, NonUDPProtocolRejected) {
    auto pkt = make_udp_pkt(9000, 0x06); // TCP
    auto sp  = std::span<const uint8_t>(pkt.data() + 14, pkt.size() - 14);
    EXPECT_EQ(parse_ipv4(sp), nullptr);
}

// ------------------------------ UDP tests ------------------------------------

TEST(UDP, ValidPacket) {
    auto pkt = make_udp_pkt(9000);
    auto sp  = std::span<const uint8_t>(pkt.data() + 34, pkt.size() - 34);
    std::span<const uint8_t> payload;
    const UDPHeader* udp = parse_udp(sp, payload, 9000);
    ASSERT_NE(udp, nullptr);
    EXPECT_EQ(ntohs(udp->dst_port), 9000u);
    EXPECT_EQ(ntohs(udp->src_port), 12345u);
}

TEST(UDP, PortFilterMismatch) {
    auto pkt = make_udp_pkt(9000);
    auto sp  = std::span<const uint8_t>(pkt.data() + 34, pkt.size() - 34);
    std::span<const uint8_t> payload;
    EXPECT_EQ(parse_udp(sp, payload, 8888), nullptr);
}

TEST(UDP, PortFilterZeroAcceptsAny) {
    auto pkt = make_udp_pkt(1234);
    auto sp  = std::span<const uint8_t>(pkt.data() + 34, pkt.size() - 34);
    std::span<const uint8_t> payload;
    EXPECT_NE(parse_udp(sp, payload, 0), nullptr); // port_filter=0 → accept any
}

// ------------------------------ PcapReader -----------------------------------

#include "capture/pcap_reader.hpp"
#include <cstdio>
#include <string>
#include <vector>
#include <unistd.h>

// A capture taken with a large snaplen (65535 is the tcpdump default) can hold
// frames bigger than Packet::data. The reader must report only the bytes it
// actually copied, otherwise every span built from (data, caplen) reads past
// the end of the Packet.
TEST(PcapReader, OversizedFrameCaplenClampedToBuffer) {
    const size_t frame_len = MAX_PACKET_SIZE + 1000;
    std::string path = "/tmp/mda_oversized_" + std::to_string(getpid()) + ".pcap";

    FILE* f = std::fopen(path.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    const uint32_t ghdr[6] = {0xa1b2c3d4u, 0x00040002u, 0, 0, 65535, 1};
    std::fwrite(ghdr, sizeof(ghdr), 1, f);
    const uint32_t rhdr[4] = {1, 0, static_cast<uint32_t>(frame_len),
                              static_cast<uint32_t>(frame_len)};
    std::fwrite(rhdr, sizeof(rhdr), 1, f);
    std::vector<uint8_t> frame(frame_len, 0xAB);
    std::fwrite(frame.data(), 1, frame.size(), f);
    std::fclose(f);

    PcapReader reader(path);
    ASSERT_TRUE(reader.is_open()) << reader.error();
    auto pkt = reader.next_packet();
    std::remove(path.c_str());
    ASSERT_TRUE(pkt.has_value());

    EXPECT_EQ(pkt->len, frame_len);              // wire length is preserved
    ASSERT_LE(pkt->caplen, MAX_PACKET_SIZE);     // but caplen fits the buffer

    // Walking the captured bytes must stay inside the Packet.
    auto raw = std::span<const uint8_t>(pkt->data, pkt->caplen);
    size_t ab = 0;
    for (uint8_t b : raw) ab += (b == 0xAB);
    EXPECT_EQ(ab, MAX_PACKET_SIZE);
}
