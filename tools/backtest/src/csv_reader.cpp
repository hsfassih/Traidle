#include "csv_reader.h"

#include "utils/candle_builder.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace backtest {
namespace {

constexpr int64_t kMsPerSecond = 1000;
constexpr int64_t kMsPerMinute = 60 * kMsPerSecond;
constexpr int64_t kMsPerHour = 60 * kMsPerMinute;
constexpr int64_t kMsPerDay = 24 * kMsPerHour;
constexpr size_t kTotalColumns = 23;
constexpr size_t kFirstIndicatorColumn = 5;
constexpr size_t kLastIndicatorColumn = 18;
constexpr size_t kOpenColumn = 19;
constexpr size_t kHighColumn = 20;
constexpr size_t kLowColumn = 21;
constexpr size_t kCloseColumn = 22;
constexpr std::array<const char*, kStoredIndicatorCount> kIndicatorColumns = {
    "sma",          "ema",      "macd_line", "macd_signal", "macd_histogram",
    "rsi",          "stoch_k",  "stoch_d",   "bb_middle",   "bb_upper",
    "bb_lower",     "atr",      "vwap",      "obv"};
constexpr std::array<std::string_view, kTotalColumns> kHeader = {
    "timestamp", "base_volume", "quote_volume", "taker_buy_base_volume",
    "taker_buy_quote_volume", "sma", "ema", "macd_line", "macd_signal",
    "macd_histogram", "rsi", "stoch_k", "stoch_d", "bb_middle", "bb_upper",
    "bb_lower", "atr", "vwap", "obv", "open", "high", "low", "close"};

bool parseDigits(std::string_view text, size_t offset, size_t count, int& value) {
    if (offset + count > text.size()) {
        return false;
    }
    value = 0;
    for (size_t i = 0; i < count; ++i) {
        const char digit = text[offset + i];
        if (digit < '0' || digit > '9') {
            return false;
        }
        value = value * 10 + digit - '0';
    }
    return true;
}

int64_t daysFromCivil(int year, unsigned month, unsigned day) {
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yearOfEra = static_cast<unsigned>(year - era * 400);
    const unsigned monthPrime = month > 2 ? month - 3 : month + 9;
    const unsigned dayOfYear = (153 * monthPrime + 2) / 5 + day - 1;
    const unsigned dayOfEra =
        yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return static_cast<int64_t>(era) * 146097 + dayOfEra - 719468;
}

unsigned daysInMonth(int year, unsigned month) {
    static constexpr std::array<unsigned, 12> days = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 0;
    }
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return month == 2 && leap ? 29 : days[month - 1];
}

bool parseNumber(const std::string& text, double& value) {
    if (text.empty()) {
        return false;
    }
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, value, std::chars_format::general);
    return parsed.ec == std::errc() && parsed.ptr == end;
}

std::vector<std::string> splitFields(const std::string& line) {
    std::vector<std::string> fields;
    size_t start = 0;
    while (true) {
        const size_t comma = line.find(',', start);
        if (comma == std::string::npos) {
            fields.emplace_back(line.substr(start));
            break;
        }
        fields.emplace_back(line.substr(start, comma - start));
        start = comma + 1;
    }
    return fields;
}

bool isHeader(const std::vector<std::string>& fields) {
    if (fields.size() != kHeader.size()) {
        return false;
    }
    for (size_t i = 0; i < kHeader.size(); ++i) {
        if (std::string_view(fields[i]) != kHeader[i]) {
            return false;
        }
    }
    return true;
}

void countWidthError(CsvDiagnostics& diagnostics, size_t width) {
    if (width == 5 || width == 9 || width == 10) {
        ++diagnostics.legacyRowWidth;
    } else {
        ++diagnostics.wrongWidth;
    }
}

}  // namespace

std::optional<int64_t> parseCsvTimestampUtc(const std::string& value) {
    const std::string_view text(value);
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    if (text.size() != 19 || !parseDigits(text, 0, 4, year) || text[4] != '-' ||
        !parseDigits(text, 5, 2, month) || text[7] != '-' ||
        !parseDigits(text, 8, 2, day) || text[10] != ' ' ||
        !parseDigits(text, 11, 2, hour) || text[13] != ':' ||
        !parseDigits(text, 14, 2, minute) || text[16] != ':' ||
        !parseDigits(text, 17, 2, second) || month < 1 || month > 12 ||
        day < 1 || day > static_cast<int>(daysInMonth(year, static_cast<unsigned>(month))) ||
        hour > 23 || minute > 59 || second > 59) {
        return std::nullopt;
    }
    const int64_t days = daysFromCivil(year, static_cast<unsigned>(month),
                                      static_cast<unsigned>(day));
    return days * kMsPerDay + hour * kMsPerHour + minute * kMsPerMinute +
           second * kMsPerSecond;
}

CsvReadResult readCsv(std::istream& input, const candle_builder::IntervalSpec& timeframe) {
    CsvReadResult result;
    std::unordered_set<int64_t> seen;
    std::optional<int64_t> latestArrived;
    std::string line;
    while (std::getline(input, line)) {
        ++result.diagnostics.physicalLines;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        const auto fields = splitFields(line);
        if (isHeader(fields)) {
            ++result.diagnostics.headerSkipped;
            continue;
        }
        if (fields.size() != kTotalColumns) {
            countWidthError(result.diagnostics, fields.size());
            continue;
        }

        const auto openMs = parseCsvTimestampUtc(fields[0]);
        if (!openMs) {
            ++result.diagnostics.badTimestamp;
            continue;
        }

        std::array<double, 4> volumeFields{};
        bool numericFieldsValid = true;
        for (size_t i = 1; i <= 4; ++i) {
            if (!parseNumber(fields[i], volumeFields[i - 1]) ||
                !std::isfinite(volumeFields[i - 1])) {
                numericFieldsValid = false;
                break;
            }
        }
        StoredIndicators stored;
        if (numericFieldsValid) {
            for (size_t i = kFirstIndicatorColumn; i <= kLastIndicatorColumn; ++i) {
                if (fields[i].empty()) {
                    continue;
                }
                double value = 0.0;
                if (!parseNumber(fields[i], value) || !std::isfinite(value)) {
                    numericFieldsValid = false;
                    break;
                }
                stored.values[i - kFirstIndicatorColumn] = value;
            }
        }
        std::array<double, 4> ohlc{};
        if (numericFieldsValid) {
            const std::array<size_t, 4> columns = {
                kOpenColumn, kHighColumn, kLowColumn, kCloseColumn};
            for (size_t i = 0; i < columns.size(); ++i) {
                if (!parseNumber(fields[columns[i]], ohlc[i])) {
                    numericFieldsValid = false;
                    break;
                }
            }
        }
        if (!numericFieldsValid) {
            ++result.diagnostics.nonNumericRequiredField;
            continue;
        }
        if (std::any_of(volumeFields.begin(), volumeFields.end(),
                        [](double value) { return value < 0.0; })) {
            ++result.diagnostics.negativeVolume;
            continue;
        }

        const double open = ohlc[0];
        const double high = ohlc[1];
        const double low = ohlc[2];
        const double close = ohlc[3];
        if (!std::isfinite(open) || !std::isfinite(high) || !std::isfinite(low) ||
            !std::isfinite(close) || open <= 0.0 || high <= 0.0 || low <= 0.0 ||
            close <= 0.0 || high < std::max({open, close, low}) ||
            low > std::min({open, close, high})) {
            ++result.diagnostics.invalidOhlc;
            continue;
        }
        if (candle_builder::bucketOpen(timeframe, *openMs) != *openMs) {
            ++result.diagnostics.misalignedOpen;
            continue;
        }
        if (seen.find(*openMs) != seen.end()) {
            ++result.diagnostics.duplicateTimestamp;
            continue;
        }
        if (latestArrived && *openMs < *latestArrived) {
            ++result.diagnostics.outOfOrder;
        }
        latestArrived = latestArrived ? std::max(*latestArrived, *openMs) : *openMs;
        seen.insert(*openMs);
        result.rows.push_back(CsvRow{
            Bar{*openMs, candle_builder::bucketEnd(timeframe, *openMs) - 1, open, high,
                low, close, volumeFields[0]},
            std::move(stored)});
    }
    if (input.bad()) {
        throw std::runtime_error("failed while reading CSV stream");
    }

    std::sort(result.rows.begin(), result.rows.end(),
              [](const CsvRow& left, const CsvRow& right) {
                  return left.bar.openMs < right.bar.openMs;
              });
    result.diagnostics.acceptedRows = result.rows.size();
    for (size_t i = 1; i < result.rows.size(); ++i) {
        const int64_t previousOpen = result.rows[i - 1].bar.openMs;
        const int64_t currentOpen = result.rows[i].bar.openMs;
        const int64_t expectedNext = candle_builder::bucketEnd(timeframe, previousOpen);
        if (currentOpen > expectedNext) {
            ++result.diagnostics.missingCandleGaps;
            result.diagnostics.largestGapMs =
                std::max(result.diagnostics.largestGapMs, currentOpen - previousOpen);
        }
    }
    return result;
}

CsvReadResult readCsvFile(const std::filesystem::path& path,
                          const candle_builder::IntervalSpec& timeframe) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot read CSV file: " + path.string());
    }
    return readCsv(input, timeframe);
}

}  // namespace backtest
