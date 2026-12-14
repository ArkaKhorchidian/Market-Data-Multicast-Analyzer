#pragma once
// Apply one decoded feed message to a BookReconstructor.
//
// Shared by analyzer and book_viewer so that every tool maps feed events to
// book operations the same way.

#include "analysis/book_reconstructor.hpp"
#include "decode/feed/feed_message.hpp"

namespace mda {

// Returns true if the message is a book event (add, delete, execute, replace
// or trade print), false for heartbeats and undecoded messages.
inline bool apply_to_book(BookReconstructor& book, const FeedMessage& msg,
                          uint64_t timestamp_ns) {
    switch (msg.msg_type) {
        case MsgType::Add:
            book.on_add(msg.order_id, msg.side, msg.price, msg.quantity, timestamp_ns);
            return true;
        case MsgType::Delete:
            book.on_delete(msg.order_id, timestamp_ns);
            return true;
        case MsgType::Execute:
            book.on_execute(msg.order_id, msg.quantity, timestamp_ns);
            return true;
        case MsgType::Replace:
            book.on_replace(msg.orig_order_id, msg.order_id, msg.price,
                            msg.quantity, timestamp_ns);
            return true;
        case MsgType::Trade:
            book.on_trade(msg.price, msg.quantity, timestamp_ns);
            return true;
        default:
            return false;
    }
}

} // namespace mda
