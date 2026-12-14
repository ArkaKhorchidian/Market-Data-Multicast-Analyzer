#include "analysis/burst_detector.hpp"
#include "util/timestamp.hpp"
#include <sstream>
#include <iomanip>

namespace mda {

BurstDetector::BurstDetector(uint32_t min_packets, uint64_t window_ns)
    : min_packets_(min_packets), window_ns_(window_ns) {}

std::optional<BurstDetector::BurstEvent>
BurstDetector::on_packet(uint64_t timestamp_ns) {
    window_.push_back(timestamp_ns);

    // Evict timestamps that have fallen outside the sliding window
    while (!window_.empty() && timestamp_ns - window_.front() > window_ns_)
        window_.pop_front();

    auto update_timing = [](BurstEvent& ev) {
        double dur_ns  = static_cast<double>(ev.end_ns - ev.start_ns);
        ev.duration_us = dur_ns / 1000.0;
        ev.implied_rate_mpps = (dur_ns > 0)
            ? static_cast<double>(ev.packet_count) / dur_ns * 1000.0
            : 0.0;
    };

    if (window_.size() < min_packets_) {
        in_burst_ = false;          // rate fell below threshold: burst is over
        return std::nullopt;
    }

    if (in_burst_) {
        // Still inside the same burst: extend it, do not raise a new event.
        BurstEvent& ev = bursts_.back();
        ev.end_ns = timestamp_ns;
        ++ev.packet_count;
        update_timing(ev);
        return std::nullopt;
    }

    in_burst_ = true;
    BurstEvent ev{};
    ev.start_ns     = window_.front();
    ev.end_ns       = timestamp_ns;
    ev.packet_count = static_cast<uint32_t>(window_.size());
    update_timing(ev);
    bursts_.push_back(ev);
    return ev;
}

std::string BurstDetector::report() const {
    std::ostringstream oss;
    oss << "\nBurst Detection Report\n"
        << "======================\n"
        << "Total bursts detected: " << bursts_.size() << "\n";
    if (!bursts_.empty()) {
        oss << "\nBurst Events:\n";
        for (const auto& ev : bursts_) {
            oss << format_ns_hms(ev.start_ns)
                << "  count=" << ev.packet_count
                << std::fixed << std::setprecision(2)
                << "  duration=" << ev.duration_us << " us"
                << "  rate=" << ev.implied_rate_mpps << " Mpps\n";
        }
    }
    return oss.str();
}

} // namespace mda
