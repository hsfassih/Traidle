#pragma once

#include "utils/candle_builder.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <optional>
#include <string>
#include <vector>

namespace backtest {

constexpr size_t kStoredIndicatorCount = 14;

struct Bar {
    int64_t openMs = 0;
    int64_t closeMs = 0;
    double o = 0.0;
    double h = 0.0;
    double l = 0.0;
    double c = 0.0;
    double baseVolume = 0.0;
};

struct StoredIndicators {
    std::array<std::optional<double>, kStoredIndicatorCount> values{};
};

struct CsvRow {
    Bar bar;
    StoredIndicators storedIndicators;
};

struct CsvDiagnostics {
    uint64_t physicalLines = 0;
    uint64_t acceptedRows = 0;
    uint64_t headerSkipped = 0;
    uint64_t wrongWidth = 0;
    uint64_t badTimestamp = 0;
    uint64_t nonNumericRequiredField = 0;
    uint64_t invalidOhlc = 0;
    uint64_t negativeVolume = 0;
    uint64_t duplicateTimestamp = 0;
    uint64_t outOfOrder = 0;
    uint64_t misalignedOpen = 0;
    uint64_t legacyRowWidth = 0;
    uint64_t missingCandleGaps = 0;
    int64_t largestGapMs = 0;
};

struct CsvReadResult {
    std::vector<CsvRow> rows;
    CsvDiagnostics diagnostics;
};

CsvReadResult readCsv(std::istream& input, const candle_builder::IntervalSpec& timeframe);
CsvReadResult readCsvFile(const std::filesystem::path& path,
                          const candle_builder::IntervalSpec& timeframe);
std::optional<int64_t> parseCsvTimestampUtc(const std::string& value);

}  // namespace backtest
