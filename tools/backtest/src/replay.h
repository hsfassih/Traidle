#pragma once

#include "csv_reader.h"
#include "history_store.h"
#include "smc-ict/smc_engine.h"
#include "utils/indicators.h"

#include <array>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace backtest {

struct IndicatorColumnResult {
    double maxRelativeError = 0.0;
    uint64_t blankMismatches = 0;
};

struct IndicatorEquivalence {
    std::array<IndicatorColumnResult, kStoredIndicatorCount> columns{};
    bool pass = true;
};

struct TimeframeReplayStats {
    std::string timeframe;
    uint64_t candles = 0;
    uint64_t swings = 0;
    uint64_t fvgs = 0;
    uint64_t orderBlocks = 0;
    uint64_t structuralEvents = 0;
    uint64_t bos = 0;
    uint64_t choch = 0;
    int64_t firstOpenMs = 0;
    int64_t lastOpenMs = 0;
};

struct TimeframeRuntime {
    indicators::IndicatorEngine indicatorEngine;
    smc::SmcEngine smcEngine;
};

class AsOfAccessor {
public:
    AsOfAccessor(const HistoryStore& history,
                 const std::map<std::string, TimeframeRuntime>& runtimes)
        : history_(&history), runtimes_(&runtimes) {}

    const HistoryEntry* latest(const std::string& timeframe) const;
    const HistoryEntry* bar(const std::string& timeframe, size_t k = 0) const;
    smc::SmcView view(const std::string& timeframe) const;
    const HistoryStore& history() const { return *history_; }

private:
    const HistoryStore* history_;
    const std::map<std::string, TimeframeRuntime>* runtimes_;
};

struct ClosedCandleContext {
    std::string_view timeframe;
    const Bar& bar;
    const indicators::IndicatorSnapshot& indicators;
    smc::SmcUpdate smcUpdate;
    smc::SmcView smcView;
    AsOfAccessor asOf;
};

using CloseCallback = std::function<void(const ClosedCandleContext&)>;

struct ReplayResult {
    uint64_t candles = 0;
    std::string replayDigest;
    std::vector<TimeframeReplayStats> timeframes;
    IndicatorEquivalence indicatorEquivalence;
};

ReplayResult replaySymbol(const std::string& symbol,
                          const std::map<std::string, CsvReadResult>& series,
                          size_t historyDepth, bool checkStoredIndicators,
                          const CloseCallback& onClose);

}  // namespace backtest
