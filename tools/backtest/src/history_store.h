#pragma once

#include "csv_reader.h"
#include "smc-ict/smc_types.h"
#include "utils/indicators.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace backtest {

struct HistoryEntry {
    uint64_t sequence = 0;
    Bar bar;
    indicators::IndicatorSnapshot indicators;
    smc::Bias bias = smc::Bias::Undetermined;
    std::string killZone = "none";
};

class HistoryStore {
public:
    explicit HistoryStore(size_t depth = 4096);

    void append(const std::string& timeframe, const Bar& bar,
                const indicators::IndicatorSnapshot& snapshot, smc::Bias bias,
                const std::string& killZone);
    const HistoryEntry* bar(const std::string& timeframe, size_t k = 0) const;
    size_t size(const std::string& timeframe) const;
    size_t depth() const { return depth_; }

private:
    struct Ring {
        explicit Ring(size_t capacity) : entries(capacity) {}
        std::vector<HistoryEntry> entries;
        size_t next = 0;
        size_t count = 0;
        uint64_t sequence = 0;
    };

    size_t depth_;
    std::map<std::string, Ring> rings_;
};

}  // namespace backtest
