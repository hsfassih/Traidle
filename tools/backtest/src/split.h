#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace backtest {

struct GlobalSplit {
    int64_t startMs = 0;
    int64_t trainEndMs = 0;
    int64_t validationEndMs = 0;
    int64_t endMs = 0;
    std::array<double, 3> fractions{{0.70, 0.15, 0.15}};
};

GlobalSplit computeGlobalSplit(int64_t startMs, int64_t endMs,
                               std::array<double, 3> fractions = {{0.70, 0.15, 0.15}});
std::string splitForTime(const GlobalSplit& split, int64_t timeMs);
std::string embargoFormula(const std::string& timeframeLabel);

}  // namespace backtest
