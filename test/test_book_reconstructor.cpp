#include <gtest/gtest.h>
#include "analysis/book_reconstructor.hpp"

using namespace mda;

TEST(BookReconstructor, EmptyBook) {
    BookReconstructor book;
    EXPECT_EQ(book.best_bid(), 0);
    EXPECT_EQ(book.best_ask(), 0);
    EXPECT_TRUE(book.bids(5).empty());
    EXPECT_TRUE(book.asks(5).empty());
}

TEST(BookReconstructor, AddBidSortedDesc) {
    BookReconstructor book;
    book.on_add(1, 'B', 100, 10, 1000);
    book.on_add(2, 'B', 200, 20, 2000);
    book.on_add(3, 'B', 300, 30, 3000);
    EXPECT_EQ(book.best_bid(), 300);
    auto levels = book.bids(5);
    ASSERT_EQ(levels.size(), 3u);
    EXPECT_EQ(levels[0].price, 300); // best first
    EXPECT_EQ(levels[1].price, 200);
    EXPECT_EQ(levels[2].price, 100);
}

TEST(BookReconstructor, AddAskSortedAsc) {
    BookReconstructor book;
    book.on_add(1, 'S', 300, 10, 1000);
    book.on_add(2, 'S', 100, 20, 2000);
    book.on_add(3, 'S', 200, 30, 3000);
    EXPECT_EQ(book.best_ask(), 100);
    auto levels = book.asks(5);
    ASSERT_EQ(levels.size(), 3u);
    EXPECT_EQ(levels[0].price, 100); // best first
    EXPECT_EQ(levels[1].price, 200);
    EXPECT_EQ(levels[2].price, 300);
}

TEST(BookReconstructor, DeleteBestBid) {
    BookReconstructor book;
    book.on_add(1, 'B', 10000, 100, 1000);
    book.on_add(2, 'B', 10100, 200, 2000);
    book.on_delete(2, 3000); // remove best bid
    EXPECT_EQ(book.best_bid(), 10000);
}

TEST(BookReconstructor, SpreadAndMid) {
    BookReconstructor book;
    book.on_add(1, 'B', 14995, 200, 1000);
    book.on_add(2, 'S', 15000, 300, 2000);
    EXPECT_EQ(book.spread(),    5);
    EXPECT_EQ(book.mid_price(), 14997); // integer division
}

TEST(BookReconstructor, DepthLimit) {
    BookReconstructor book;
    for (int i = 1; i <= 10; ++i)
        book.on_add(static_cast<uint64_t>(i), 'B', i * 100, 50, 1000);
    auto bids = book.bids(3);
    EXPECT_EQ(bids.size(), 3u);
}

TEST(BookReconstructor, Execute) {
    BookReconstructor book;
    book.on_add(1, 'S', 10000, 200, 1000);
    book.on_execute(1, 100, 2000); // partial fill
    auto asks = book.asks(1);
    ASSERT_EQ(asks.size(), 1u);
    EXPECT_EQ(asks[0].qty, 100u);
}

TEST(BookReconstructor, ExecuteFullRemoves) {
    BookReconstructor book;
    book.on_add(1, 'S', 10000, 100, 1000);
    book.on_execute(1, 100, 2000); // full fill
    EXPECT_TRUE(book.asks(5).empty());
}

// A partial execution leaves the order resting: the level must keep counting it.
TEST(BookReconstructor, PartialExecuteKeepsOrderCount) {
    BookReconstructor book;
    book.on_add(1, 'S', 10000, 200, 1000);
    book.on_add(2, 'S', 10000, 300, 1000);
    book.on_execute(1, 50, 2000);
    auto asks = book.asks(1);
    ASSERT_EQ(asks.size(), 1u);
    EXPECT_EQ(asks[0].qty, 450u);
    EXPECT_EQ(asks[0].order_count, 2u);

    book.on_execute(1, 150, 3000);       // order 1 now fully filled
    asks = book.asks(1);
    ASSERT_EQ(asks.size(), 1u);
    EXPECT_EQ(asks[0].qty, 300u);
    EXPECT_EQ(asks[0].order_count, 1u);
}

// An execution larger than the order (e.g. after a missed message) may only
// remove that order's own shares, never other orders at the same price.
TEST(BookReconstructor, OverExecuteOnlyRemovesOwnShares) {
    BookReconstructor book;
    book.on_add(1, 'B', 10000, 100, 1000);
    book.on_add(2, 'B', 10000, 400, 1000);
    book.on_execute(1, 250, 2000);
    auto bids = book.bids(1);
    ASSERT_EQ(bids.size(), 1u);
    EXPECT_EQ(bids[0].qty, 400u);
    EXPECT_EQ(bids[0].order_count, 1u);
    EXPECT_TRUE(book.is_stale());
}

TEST(BookReconstructor, StaleOnMissingDelete) {
    BookReconstructor book;
    EXPECT_FALSE(book.is_stale());
    book.on_delete(9999, 1000); // order not found
    EXPECT_TRUE(book.is_stale());
}

TEST(BookReconstructor, Replace) {
    BookReconstructor book;
    book.on_add(1, 'B', 10000, 100, 1000);
    book.on_replace(1, 2, 10050, 150, 2000); // improve price and qty
    EXPECT_EQ(book.best_bid(), 10050);
    auto bids = book.bids(1);
    ASSERT_EQ(bids.size(), 1u);
    EXPECT_EQ(bids[0].qty, 150u);
}

TEST(BookReconstructor, MarkStaleManual) {
    BookReconstructor book;
    EXPECT_FALSE(book.is_stale());
    book.mark_stale();
    EXPECT_TRUE(book.is_stale());
}

// ------------------- ITCH executions / replaces reach the book ----------------

#include "analysis/feed_dispatch.hpp"
#include "decode/feed/itch_lite.hpp"
#include <vector>

namespace {
void be(std::vector<uint8_t>& v, size_t off, uint64_t x, int n) {
    for (int i = 0; i < n; ++i) v[off + i] = static_cast<uint8_t>(x >> (8 * (n - 1 - i)));
}
std::vector<uint8_t> itch_add(uint64_t ref, char side, uint32_t shares, uint32_t px) {
    std::vector<uint8_t> m(36, 0);
    m[0] = 'A'; be(m, 11, ref, 8); m[19] = static_cast<uint8_t>(side);
    be(m, 20, shares, 4); be(m, 32, px, 4);
    return m;
}
std::vector<uint8_t> itch_exec(uint64_t ref, uint32_t shares) {
    std::vector<uint8_t> m(31, 0);
    m[0] = 'E'; be(m, 11, ref, 8); be(m, 19, shares, 4);
    return m;
}
std::vector<uint8_t> itch_replace(uint64_t old_ref, uint64_t new_ref,
                                  uint32_t shares, uint32_t px) {
    std::vector<uint8_t> m(35, 0);
    m[0] = 'U'; be(m, 11, old_ref, 8); be(m, 19, new_ref, 8);
    be(m, 27, shares, 4); be(m, 31, px, 4);
    return m;
}
void feed(BookReconstructor& book, const std::vector<uint8_t>& m) {
    auto msg = parse_itch_message({m.data(), m.size()});
    ASSERT_TRUE(msg.has_value());
    apply_to_book(book, *msg, 1000);
}
} // namespace

TEST(BookReconstructor, ItchOrderExecutedReducesRestingOrder) {
    BookReconstructor book;
    feed(book, itch_add(7, 'S', 300, 1'000'000));     // 300 @ 100.0000
    feed(book, itch_exec(7, 100));
    auto asks = book.asks(1);
    ASSERT_EQ(asks.size(), 1u);
    EXPECT_EQ(asks[0].qty, 200u);
    feed(book, itch_exec(7, 200));
    EXPECT_TRUE(book.asks(5).empty());
    EXPECT_FALSE(book.is_stale());
}

TEST(BookReconstructor, ItchOrderReplaceMovesOrder) {
    BookReconstructor book;
    feed(book, itch_add(7, 'B', 100, 1'000'000));     // bid 100 @ 100.0000
    feed(book, itch_replace(7, 8, 150, 1'000'500));   // -> 150 @ 100.0500
    auto bids = book.bids(5);
    ASSERT_EQ(bids.size(), 1u);                       // old level is gone
    EXPECT_EQ(bids[0].price, 1'000'500LL * 10000);
    EXPECT_EQ(bids[0].qty, 150u);
    EXPECT_TRUE(book.asks(5).empty());                // stays on the bid side
    EXPECT_FALSE(book.is_stale());
}
