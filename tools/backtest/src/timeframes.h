#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace backtest {

struct TimeframeInfo {
    std::string_view label;
    std::string binanceInterval;
    std::string csvFilename;
    std::optional<int64_t> minutes;
};

const std::array<TimeframeInfo, 15>& timeframes();
const std::array<std::string_view, 8>& timeframeLadder();
const TimeframeInfo* findTimeframe(std::string_view label);

}  // namespace backtest
