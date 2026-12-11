#include "split.h"

#include "timeframes.h"

#include <cmath>
#include <stdexcept>

namespace backtest {

GlobalSplit computeGlobalSplit(int64_t startMs, int64_t endMs,
                               std::array<double, 3> fractions) {
    if (endMs < startMs) {
        throw std::invalid_argument("split end precedes split start");
    }
    for (double fraction : fractions) {
        if (!std::isfinite(fraction) || fraction < 0.0) {
            throw std::invalid_argument("split fractions must be finite and non-negative");
        }
    }
    const double total = fractions[0] + fractions[1] + fractions[2];
    if (std::abs(total - 1.0) > 1e-12) {
        throw std::invalid_argument("split fractions must sum to one");
    }
    const int64_t span = endMs - startMs;
    const int64_t trainEnd = startMs + static_cast<int64_t>(std::floor(span * fractions[0]));
    const int64_t validationEnd =
        startMs + static_cast<int64_t>(std::floor(span * (fractions[0] + fractions[1])));
    return GlobalSplit{startMs, trainEnd, validationEnd, endMs, fractions};
}

std::string splitForTime(const GlobalSplit& split, int64_t timeMs) {
    if (timeMs < split.startMs || timeMs > split.endMs) {
        return "unassigned";
    }
    if (timeMs < split.trainEndMs) {
        return "train";
    }
    if (timeMs < split.validationEndMs) {
        return "validation";
    }
    return "test";
}

std::string embargoFormula(const std::string& timeframeLabel) {
    if (findTimeframe(timeframeLabel) == nullptr) {
        throw std::invalid_argument("unsupported timeframe: " + timeframeLabel);
    }
    return "BT_MAX_BARS_IN_TRADE x " + timeframeLabel + " interval";
}

}  // namespace backtest
