#include "timeframes.h"

#include "utils/candlesticks.h"
#include "utils/pipeline_common.h"

#include <array>
#include <stdexcept>

namespace backtest {
namespace {

const std::array<TimeframeInfo, 15>& makeTimeframes() {
    static const std::array<TimeframeInfo, 15> values = [] {
        constexpr std::array<std::string_view, 15> labels = {
            "1m", "3m", "5m", "15m", "30m", "1h", "2h", "4h", "6h",
            "8h", "12h", "1d", "3d", "1w", "1mo"};
        constexpr std::array<int64_t, 14> fixedMinutes = {
            1, 3, 5, 15, 30, 60, 120, 240, 360, 480, 720, 1440, 4320, 10080};
        std::array<TimeframeInfo, 15> result{};
        for (size_t i = 0; i < labels.size(); ++i) {
            const auto binance = candlesticks::toBinanceInterval(std::string(labels[i]));
            if (!binance) {
                throw std::logic_error("catalog timeframe is unsupported: " + std::string(labels[i]));
            }
            const auto file = pipeline::englishNameForInterval(*binance);
            if (!file) {
                throw std::logic_error("timeframe has no CSV mapping: " + *binance);
            }
            result[i] = TimeframeInfo{labels[i], *binance, *file + ".csv",
                                      i == 14 ? std::nullopt
                                              : std::optional<int64_t>(fixedMinutes[i])};
        }
        return result;
    }();
    return values;
}

}  // namespace

const std::array<TimeframeInfo, 15>& timeframes() {
    return makeTimeframes();
}

const std::array<std::string_view, 8>& timeframeLadder() {
    static constexpr std::array<std::string_view, 8> ladder = {
        "1m", "5m", "15m", "1h", "4h", "1d", "1w", "1mo"};
    return ladder;
}

const TimeframeInfo* findTimeframe(std::string_view label) {
    const auto& all = timeframes();
    for (const auto& item : all) {
        if (item.label == label) {
            return &item;
        }
    }
    return nullptr;
}

}  // namespace backtest
