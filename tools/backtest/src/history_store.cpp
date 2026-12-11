#include "history_store.h"

#include <stdexcept>
#include <utility>

namespace backtest {

HistoryStore::HistoryStore(size_t depth) : depth_(depth) {
    if (depth_ == 0) {
        throw std::invalid_argument("history depth must be greater than zero");
    }
}

void HistoryStore::append(const std::string& timeframe, const Bar& bar,
                          const indicators::IndicatorSnapshot& snapshot, smc::Bias bias,
                          const std::string& killZone) {
    auto it = rings_.find(timeframe);
    if (it == rings_.end()) {
        it = rings_.emplace(timeframe, Ring(depth_)).first;
    }
    Ring& ring = it->second;
    ring.entries[ring.next] = HistoryEntry{ring.sequence++, bar, snapshot, bias, killZone};
    ring.next = (ring.next + 1) % depth_;
    if (ring.count < depth_) {
        ++ring.count;
    }
}

const HistoryEntry* HistoryStore::bar(const std::string& timeframe, size_t k) const {
    const auto it = rings_.find(timeframe);
    if (it == rings_.end() || k >= it->second.count) {
        return nullptr;
    }
    const Ring& ring = it->second;
    const size_t index = (ring.next + depth_ - 1 - k) % depth_;
    return &ring.entries[index];
}

size_t HistoryStore::size(const std::string& timeframe) const {
    const auto it = rings_.find(timeframe);
    return it == rings_.end() ? 0 : it->second.count;
}

}  // namespace backtest
