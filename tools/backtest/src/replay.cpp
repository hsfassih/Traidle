#include "replay.h"

#include "sha256.h"
#include "timeframes.h"
#include "utils/candle_builder.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <system_error>

namespace backtest {
namespace {

struct Cursor {
    size_t timeframeIndex = 0;
    size_t rowIndex = 0;
    int64_t closeMs = 0;
};

struct PendingClose {
    size_t timeframeIndex = 0;
    const HistoryEntry* historyEntry = nullptr;
    smc::SmcUpdate update;
};

bool cursorLater(const Cursor& left, const Cursor& right) {
    if (left.closeMs != right.closeMs) {
        return left.closeMs > right.closeMs;
    }
    if (left.timeframeIndex != right.timeframeIndex) {
        return left.timeframeIndex > right.timeframeIndex;
    }
    return left.rowIndex > right.rowIndex;
}

candlesticks::Candlestick toCandle(const std::string& symbol, const Bar& bar) {
    return candlesticks::Candlestick{symbol, bar.openMs, bar.closeMs, bar.o, bar.h, bar.l, bar.c,
                                     bar.baseVolume, 0.0, 0.0, 0.0, true};
}

void updateEquivalence(IndicatorEquivalence& equivalence,
                       const StoredIndicators& stored,
                       const indicators::IndicatorSnapshot& computed) {
    const std::array<std::optional<double>, kStoredIndicatorCount> values = {
        computed.sma,          computed.ema,      computed.macdLine, computed.macdSignal,
        computed.macdHistogram, computed.rsi,     computed.stochK,   computed.stochD,
        computed.bbMiddle,     computed.bbUpper,  computed.bbLower,  computed.atr,
        computed.vwap,         computed.obv};
    for (size_t i = 0; i < values.size(); ++i) {
        const auto& expected = stored.values[i];
        const auto& actual = values[i];
        if (expected.has_value() != actual.has_value()) {
            ++equivalence.columns[i].blankMismatches;
            equivalence.pass = false;
        } else if (expected && actual) {
            const double scale = std::max({std::abs(*expected), std::abs(*actual), 1e-15});
            const double relativeError = std::abs(*actual - *expected) / scale;
            equivalence.columns[i].maxRelativeError =
                std::max(equivalence.columns[i].maxRelativeError, relativeError);
            if (relativeError > 1e-8) {
                equivalence.pass = false;
            }
        }
    }
}

template <typename Integer>
void addInteger(Sha256& hash, Integer value) {
    std::array<char, 32> buffer{};
    const auto converted = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (converted.ec != std::errc()) {
        throw std::runtime_error("failed formatting replay digest integer");
    }
    hash.update(buffer.data(), static_cast<size_t>(converted.ptr - buffer.data()));
}

void addFieldSeparator(Sha256& hash) {
    static constexpr char separator = '|';
    hash.update(&separator, 1);
}

void addDigestAtr(Sha256& hash, const std::optional<double>& atr) {
    std::array<char, 64> number{};
    if (!atr) {
        static constexpr char missing = '-';
        hash.update(&missing, 1);
    } else {
        const auto result = std::to_chars(number.data(), number.data() + number.size(), *atr,
                                          std::chars_format::general, 9);
        if (result.ec != std::errc()) {
            throw std::runtime_error("failed formatting replay digest ATR");
        }
        hash.update(number.data(), static_cast<size_t>(result.ptr - number.data()));
    }
}

void addDigestRecord(Sha256& hash, const std::string_view timeframe, const Bar& bar,
                     const indicators::IndicatorSnapshot& snapshot,
                     const smc::SmcUpdate& update) {
    hash.update(timeframe.data(), timeframe.size());
    addFieldSeparator(hash);
    addInteger(hash, bar.closeMs);
    addFieldSeparator(hash);
    const char* bias = smc::biasLabel(update.bias);
    hash.update(bias, std::char_traits<char>::length(bias));
    addFieldSeparator(hash);
    addInteger(hash, update.swings.size());
    addFieldSeparator(hash);
    addInteger(hash, update.fvgsFormed.size() + update.fvgsChanged.size());
    addFieldSeparator(hash);
    addInteger(hash, update.obsFormed.size() + update.obsChanged.size());
    addFieldSeparator(hash);
    addInteger(hash, update.structuralEvents.size());
    addFieldSeparator(hash);
    const char* zone = update.killZone ? smc::killZoneLabel(*update.killZone) : "none";
    hash.update(zone, std::char_traits<char>::length(zone));
    addFieldSeparator(hash);
    addDigestAtr(hash, snapshot.atr);
    static constexpr char newline = '\n';
    hash.update(&newline, 1);
}

void countEvents(TimeframeReplayStats& stats, const smc::SmcUpdate& update) {
    stats.swings += update.swings.size();
    stats.fvgs += update.fvgsFormed.size() + update.fvgsChanged.size();
    stats.orderBlocks += update.obsFormed.size() + update.obsChanged.size();
    stats.structuralEvents += update.structuralEvents.size();
    for (const auto& event : update.structuralEvents) {
        switch (event.kind) {
            case smc::StructuralEventKind::BullishBos:
            case smc::StructuralEventKind::BearishBos:
                ++stats.bos;
                break;
            case smc::StructuralEventKind::BullishChoch:
            case smc::StructuralEventKind::BearishChoch:
                ++stats.choch;
                break;
            case smc::StructuralEventKind::LiquiditySweepHigh:
            case smc::StructuralEventKind::LiquiditySweepLow:
                break;
        }
    }
}

}  // namespace

const HistoryEntry* AsOfAccessor::latest(const std::string& timeframe) const {
    return history_->bar(timeframe);
}

const HistoryEntry* AsOfAccessor::bar(const std::string& timeframe, size_t k) const {
    return history_->bar(timeframe, k);
}

smc::SmcView AsOfAccessor::view(const std::string& timeframe) const {
    const auto it = runtimes_->find(timeframe);
    if (it == runtimes_->end() || history_->bar(timeframe) == nullptr) {
        throw std::out_of_range("timeframe has no closed candle as of this event: " + timeframe);
    }
    return it->second.smcEngine.view();
}

ReplayResult replaySymbol(const std::string& symbol,
                          const std::map<std::string, CsvReadResult>& series,
                          size_t historyDepth, bool checkStoredIndicators,
                          const CloseCallback& onClose) {
    if (!onClose) {
        throw std::invalid_argument("replay callback is empty");
    }
    ReplayResult result;
    HistoryStore history(historyDepth);
    std::map<std::string, TimeframeRuntime> runtimes;
    std::vector<const TimeframeInfo*> selected;
    for (const auto& timeframe : timeframes()) {
        const auto it = series.find(std::string(timeframe.label));
        if (it == series.end()) {
            continue;
        }
        selected.push_back(&timeframe);
        runtimes.try_emplace(std::string(timeframe.label));
        TimeframeReplayStats stats;
        stats.timeframe = std::string(timeframe.label);
        if (!it->second.rows.empty()) {
            stats.firstOpenMs = it->second.rows.front().bar.openMs;
            stats.lastOpenMs = it->second.rows.back().bar.openMs;
        }
        result.timeframes.push_back(std::move(stats));
    }

    std::vector<Cursor> heap;
    heap.reserve(selected.size());
    for (size_t i = 0; i < selected.size(); ++i) {
        const auto& rows = series.at(std::string(selected[i]->label)).rows;
        if (!rows.empty()) {
            heap.push_back(Cursor{i, 0, rows.front().bar.closeMs});
        }
    }
    std::make_heap(heap.begin(), heap.end(), cursorLater);
    Sha256 digest;
    AsOfAccessor asOf(history, runtimes);
    std::vector<PendingClose> pending;
    pending.reserve(selected.size());

    while (!heap.empty()) {
        const int64_t closeMs = heap.front().closeMs;
        pending.clear();
        while (!heap.empty() && heap.front().closeMs == closeMs) {
            std::pop_heap(heap.begin(), heap.end(), cursorLater);
            Cursor cursor = heap.back();
            heap.pop_back();
            const TimeframeInfo& timeframe = *selected[cursor.timeframeIndex];
            const CsvReadResult& input = series.at(std::string(timeframe.label));
            const CsvRow& row = input.rows[cursor.rowIndex];
            TimeframeRuntime& runtime = runtimes.at(std::string(timeframe.label));
            const auto candle = toCandle(symbol, row.bar);
            const auto snapshot = runtime.indicatorEngine.update(candle);
            smc::SmcUpdate update = runtime.smcEngine.update(candle, snapshot.atr);
            const std::string killZone =
                update.killZone ? smc::killZoneLabel(*update.killZone) : "none";
            history.append(std::string(timeframe.label), row.bar, snapshot, update.bias, killZone);

            TimeframeReplayStats& stats = result.timeframes[cursor.timeframeIndex];
            if (stats.candles == 0) {
                stats.firstOpenMs = row.bar.openMs;
            }
            stats.lastOpenMs = row.bar.openMs;
            ++stats.candles;
            ++result.candles;
            countEvents(stats, update);
            addDigestRecord(digest, timeframe.label, row.bar, snapshot, update);
            if (checkStoredIndicators) {
                updateEquivalence(result.indicatorEquivalence, row.storedIndicators, snapshot);
            }
            pending.push_back(PendingClose{cursor.timeframeIndex,
                                           history.bar(std::string(timeframe.label)),
                                           std::move(update)});

            const size_t nextRow = cursor.rowIndex + 1;
            if (nextRow < input.rows.size()) {
                heap.push_back(Cursor{cursor.timeframeIndex, nextRow,
                                      input.rows[nextRow].bar.closeMs});
                std::push_heap(heap.begin(), heap.end(), cursorLater);
            }
        }
        for (auto& close : pending) {
            const TimeframeInfo& timeframe = *selected[close.timeframeIndex];
            const auto& entry = *close.historyEntry;
            const auto runtime = runtimes.find(std::string(timeframe.label));
            ClosedCandleContext context{timeframe.label,
                                        entry.bar,
                                        entry.indicators,
                                        std::move(close.update),
                                        runtime->second.smcEngine.view(),
                                        asOf};
            onClose(context);
        }
    }

    result.replayDigest = digest.hexDigest();
    return result;
}

}  // namespace backtest
