#include "csv_reader.h"
#include "history_store.h"
#include "inventory.h"
#include "replay.h"
#include "sha256.h"
#include "split.h"
#include "timeframes.h"

#include "smc-ict/smc_engine.h"
#include "utils/candle_builder.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

using namespace std;

namespace {

int gChecks = 0;
int gFailures = 0;

void check(bool value, const char* expression, int line) {
    ++gChecks;
    if (!value) {
        ++gFailures;
        cerr << "FAIL line " << line << ": " << expression << '\n';
    }
}

#define CHECK(expression) check(static_cast<bool>(expression), #expression, __LINE__)

string row(const string& timestamp, const string& volume = "1", const string& open = "100",
           const string& high = "102", const string& low = "98",
           const string& close = "101") {
    vector<string> columns(23);
    columns[0] = timestamp;
    columns[1] = volume;
    columns[2] = "10";
    columns[3] = "4";
    columns[4] = "5";
    columns[19] = open;
    columns[20] = high;
    columns[21] = low;
    columns[22] = close;
    string output;
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i != 0) output += ',';
        output += columns[i];
    }
    return output;
}

string header() {
    return "timestamp,base_volume,quote_volume,taker_buy_base_volume,taker_buy_quote_volume,"
           "sma,ema,macd_line,macd_signal,macd_histogram,rsi,stoch_k,stoch_d,bb_middle,"
           "bb_upper,bb_lower,atr,vwap,obv,open,high,low,close";
}

int64_t utc(const string& text) {
    const auto value = backtest::parseCsvTimestampUtc(text);
    CHECK(value.has_value());
    return value.value_or(0);
}

string csvTimestamp(int64_t openMs) {
    string value = candle_builder::formatUtcIso(openMs);
    value[10] = ' ';
    return value;
}

void testSha256() {
    CHECK(backtest::sha256Bytes(string()) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(backtest::sha256Bytes(string("abc")) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    backtest::Sha256 streamed;
    streamed.update("a", 1);
    streamed.update("bc", 2);
    CHECK(streamed.hexDigest() ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

void testTimeframesAndCloseTimes() {
    CHECK(backtest::timeframes().size() == 15);
    for (const auto& timeframe : backtest::timeframes()) {
        const auto spec = candle_builder::intervalFromBinance(timeframe.binanceInterval);
        CHECK(spec.has_value());
        if (spec) {
            const int64_t open = candle_builder::bucketOpen(*spec, utc("2024-03-15 12:34:00"));
            CHECK(candle_builder::bucketEnd(*spec, open) - 1 >= open);
            CHECK(candle_builder::bucketOpen(*spec, open) == open);
        }
    }
    const auto minute = candle_builder::intervalFromBinance("1m").value();
    CHECK(candle_builder::bucketEnd(minute, utc("2024-03-15 12:34:00")) - 1 ==
          utc("2024-03-15 12:34:00") + 59999);
    const auto week = candle_builder::intervalFromBinance("1w").value();
    const int64_t weekOpen = utc("2024-01-01 00:00:00");
    CHECK(candle_builder::bucketEnd(week, weekOpen) - 1 == utc("2024-01-07 23:59:59") + 999);
    const auto month = candle_builder::intervalFromBinance("1M").value();
    const array<pair<string, string>, 6> monthEnds{{
        {"2024-01-01 00:00:00", "2024-02-01 00:00:00"},
        {"2024-02-01 00:00:00", "2024-03-01 00:00:00"},
        {"2023-02-01 00:00:00", "2023-03-01 00:00:00"},
        {"2024-04-01 00:00:00", "2024-05-01 00:00:00"},
        {"2024-12-01 00:00:00", "2025-01-01 00:00:00"},
        {"2024-02-01 00:00:00", "2024-03-01 00:00:00"},
    }};
    for (const auto& value : monthEnds) {
        const int64_t open = utc(value.first);
        CHECK(candle_builder::bucketEnd(month, open) - 1 == utc(value.second) - 1);
    }
    CHECK(!backtest::findTimeframe("1M"));
    CHECK(backtest::findTimeframe("1mo")->binanceInterval == "1M");
    CHECK(backtest::findTimeframe("1mo")->csvFilename == "one_month.csv");
    CHECK(!backtest::findTimeframe("1mo")->minutes.has_value());
}

void testCsvReader() {
    const auto minute = candle_builder::intervalFromBinance("1m").value();
    string csv;
    csv += header() + "\r\n";
    csv += "junk header\r\n";
    csv += "timestamp,1,2,3,4\r\n";
    csv += row("2024-01-01 00:00:00") + "\r\n";
    csv += row("2024-01-01 00:00:00", "1", "110", "112", "108", "111") + "\r\n";
    csv += row("2024-01-01 00:02:00") + "\r\n";
    csv += row("2024-01-01 00:01:00") + "\r\n";
    csv += row("bad timestamp") + "\r\n";
    csv += row("2024-01-01 00:03:00", "not-a-number") + "\r\n";
    csv += row("2024-01-01 00:04:00", "1", "100", "99", "98", "101") + "\r\n";
    csv += row("2024-01-01 00:05:00", "-1") + "\r\n";
    csv += row("2024-01-01 00:06:00", "1", "nan", "102", "98", "101") + "\r\n";
    csv += row("2024-01-01 00:07:30") + "\r\n";
    csv += row("2024-01-01 00:04:00") + "\r\n\r\n";
    istringstream input(csv);
    const auto result = backtest::readCsv(input, minute);
    CHECK(result.diagnostics.headerSkipped == 1);
    CHECK(result.diagnostics.wrongWidth == 1);
    CHECK(result.diagnostics.legacyRowWidth == 1);
    CHECK(result.diagnostics.badTimestamp == 1);
    CHECK(result.diagnostics.nonNumericRequiredField == 1);
    CHECK(result.diagnostics.invalidOhlc == 2);
    CHECK(result.diagnostics.negativeVolume == 1);
    CHECK(result.diagnostics.duplicateTimestamp == 1);
    CHECK(result.diagnostics.outOfOrder == 1);
    CHECK(result.diagnostics.misalignedOpen == 1);
    CHECK(result.diagnostics.acceptedRows == 4);
    CHECK(result.diagnostics.missingCandleGaps == 1);
    CHECK(result.diagnostics.largestGapMs == 120000);
    CHECK(result.rows.size() == 4);
    if (result.rows.size() == 4) {
        CHECK(result.rows[0].bar.openMs == utc("2024-01-01 00:00:00"));
        CHECK(result.rows[0].bar.o == 100.0);
        CHECK(result.rows[3].bar.openMs == utc("2024-01-01 00:04:00"));
    }
}

bool sameSwing(const smc::SwingPoint& left, const smc::SwingPoint& right) {
    return left.isHigh == right.isHigh && left.price == right.price &&
           left.openTime == right.openTime && left.sequence == right.sequence &&
           left.swept == right.swept && left.sweptAtOpenTime == right.sweptAtOpenTime;
}

bool sameFvg(const smc::FairValueGap& left, const smc::FairValueGap& right) {
    return left.bullish == right.bullish && left.gapLow == right.gapLow &&
           left.gapHigh == right.gapHigh &&
           left.consequentEncroachment == right.consequentEncroachment &&
           left.formedAtOpenTime == right.formedAtOpenTime &&
           left.displacementOpenTime == right.displacementOpenTime &&
           left.confirmedAtOpenTime == right.confirmedAtOpenTime &&
           left.sequence == right.sequence && left.mitigated == right.mitigated &&
           left.filled == right.filled && left.inverted == right.inverted &&
           left.mitigatedAtOpenTime == right.mitigatedAtOpenTime &&
           left.invertedAtOpenTime == right.invertedAtOpenTime;
}

void testSmcView() {
    smc::SmcEngine engine;
    vector<candlesticks::Candlestick> candles;
    vector<optional<double>> atr;
    for (int i = 0; i < 250; ++i) {
        const double center = 100.0 + std::sin(i * 0.19) * 8.0;
        candles.push_back(candlesticks::Candlestick{
            "TEST", static_cast<int64_t>(i) * 60000,
            static_cast<int64_t>(i + 1) * 60000 - 1,
            center, center + 2.0, center - 2.0, center + std::sin(i) * 0.5,
            1.0, 0.0, 0.0, 0.0, true});
        atr.push_back(1.0);
    }
    engine.replayHistory(candles, atr);
    const auto view = engine.view();
    const auto snapshot = engine.currentSnapshot();
    CHECK(view.swingHighs.size() == snapshot.swingHighs.size());
    CHECK(view.swingLows.size() == snapshot.swingLows.size());
    CHECK(view.fvgs.size() == snapshot.fvgs.size());
    CHECK(view.balancedRanges.size() == snapshot.balancedRanges.size());
    CHECK(view.orderBlocks.size() == snapshot.orderBlocks.size());
    CHECK(view.equalLevels.size() == snapshot.equalLevels.size());
    CHECK(view.pdh == snapshot.pdh);
    CHECK(view.pdl == snapshot.pdl);
    CHECK(view.bias == snapshot.bias);
    for (size_t i = 0; i < view.swingHighs.size(); ++i) {
        CHECK(sameSwing(view.swingHighs[i], snapshot.swingHighs[i]));
    }
    for (size_t i = 0; i < view.swingLows.size(); ++i) {
        CHECK(sameSwing(view.swingLows[i], snapshot.swingLows[i]));
    }
    for (size_t i = 0; i < view.fvgs.size(); ++i) {
        CHECK(sameFvg(view.fvgs[i], snapshot.fvgs[i]));
    }
    for (size_t i = 0; i < view.balancedRanges.size(); ++i) {
        CHECK(view.balancedRanges[i].rangeLow == snapshot.balancedRanges[i].rangeLow);
        CHECK(view.balancedRanges[i].rangeHigh == snapshot.balancedRanges[i].rangeHigh);
        CHECK(view.balancedRanges[i].formedAtOpenTime ==
              snapshot.balancedRanges[i].formedAtOpenTime);
    }
    for (size_t i = 0; i < view.orderBlocks.size(); ++i) {
        CHECK(view.orderBlocks[i].bullish == snapshot.orderBlocks[i].bullish);
        CHECK(view.orderBlocks[i].subtype == snapshot.orderBlocks[i].subtype);
        CHECK(view.orderBlocks[i].zoneLow == snapshot.orderBlocks[i].zoneLow);
        CHECK(view.orderBlocks[i].zoneHigh == snapshot.orderBlocks[i].zoneHigh);
        CHECK(view.orderBlocks[i].anchorOpenTime == snapshot.orderBlocks[i].anchorOpenTime);
        CHECK(view.orderBlocks[i].invalidated == snapshot.orderBlocks[i].invalidated);
        CHECK(view.orderBlocks[i].mitigated == snapshot.orderBlocks[i].mitigated);
    }
    for (size_t i = 0; i < view.equalLevels.size(); ++i) {
        CHECK(view.equalLevels[i].isHigh == snapshot.equalLevels[i].isHigh);
        CHECK(view.equalLevels[i].priceA == snapshot.equalLevels[i].priceA);
        CHECK(view.equalLevels[i].priceB == snapshot.equalLevels[i].priceB);
        CHECK(view.equalLevels[i].openTimeA == snapshot.equalLevels[i].openTimeA);
        CHECK(view.equalLevels[i].openTimeB == snapshot.equalLevels[i].openTimeB);
    }
}

backtest::CsvReadResult syntheticSeries(const string& label, int count) {
    const auto* info = backtest::findTimeframe(label);
    const auto spec = candle_builder::intervalFromBinance(info->binanceInterval).value();
    backtest::CsvReadResult result;
    const int64_t start = utc("2024-01-01 00:00:00");
    for (int i = 0; i < count; ++i) {
        const int64_t openMs = start + i * spec.fixedMs;
        const double close = 100.0 + std::sin(i * 0.2);
        result.rows.push_back(backtest::CsvRow{
            backtest::Bar{openMs, candle_builder::bucketEnd(spec, openMs) - 1,
                          close, close + 1.0, close - 1.0, close + 0.2, 1.0},
            {}});
    }
    result.diagnostics.acceptedRows = result.rows.size();
    return result;
}

void testHistoryStoreAndReplayOrder() {
    backtest::HistoryStore history(2);
    indicators::IndicatorSnapshot snapshot;
    const auto barA = backtest::Bar{1, 2, 1, 1, 1, 1, 1};
    const auto barB = backtest::Bar{3, 4, 1, 1, 1, 1, 1};
    history.append("1m", barA, snapshot, smc::Bias::Bullish, "none");
    history.append("1m", barB, snapshot, smc::Bias::Bearish, "london");
    CHECK(history.bar("1m", 0)->bar.openMs == 3);
    CHECK(history.bar("1m", 1)->bar.openMs == 1);
    CHECK(history.bar("1m", 2) == nullptr);
    history.append("1m", backtest::Bar{5, 6, 1, 1, 1, 1, 1}, snapshot,
                   smc::Bias::Bullish, "none");
    CHECK(history.bar("1m", 1)->bar.openMs == 3);

    map<string, backtest::CsvReadResult> series;
    series.emplace("1m", syntheticSeries("1m", 16));
    series.emplace("5m", syntheticSeries("5m", 4));
    series.emplace("15m", syntheticSeries("15m", 2));
    vector<string> callbacksAtBoundary;
    bool earlierSaw15m = true;
    bool boundarySaw15m = false;
    const auto replay = backtest::replaySymbol(
        "TEST", series, 4096, false,
        [&](const backtest::ClosedCandleContext& context) {
            if (context.bar.closeMs == utc("2024-01-01 00:13:00") + 59999) {
                earlierSaw15m = context.asOf.latest("15m") != nullptr;
            }
            if (context.bar.closeMs == utc("2024-01-01 00:14:00") + 59999) {
                const auto* fifteen = context.asOf.latest("15m");
                boundarySaw15m =
                    fifteen != nullptr && fifteen->bar.closeMs == context.bar.closeMs;
                callbacksAtBoundary.emplace_back(context.timeframe);
            }
        });
    CHECK(!earlierSaw15m);
    CHECK(boundarySaw15m);
    CHECK((callbacksAtBoundary == vector<string>{"1m", "5m", "15m"}));
    CHECK(replay.candles == 22);
    CHECK(replay.replayDigest.size() == 64);
}

void testSplit() {
    const auto split = backtest::computeGlobalSplit(0, 1000);
    CHECK(split.trainEndMs == 700);
    CHECK(split.validationEndMs == 850);
    CHECK(backtest::splitForTime(split, 699) == "train");
    CHECK(backtest::splitForTime(split, 700) == "validation");
    CHECK(backtest::splitForTime(split, 850) == "test");
    CHECK(backtest::splitForTime(split, 1001) == "unassigned");
    CHECK(backtest::embargoFormula("1mo") == "BT_MAX_BARS_IN_TRADE x 1mo interval");
}

nlohmann::json readJson(const filesystem::path& path) {
    ifstream input(path);
    nlohmann::json value;
    input >> value;
    return value;
}

void writeSyntheticCsv(const filesystem::path& path, int count) {
    filesystem::create_directories(path.parent_path());
    ofstream output(path, ios::binary);
    output << header() << '\n';
    const auto start = utc("2024-01-01 00:00:00");
    for (int i = 0; i < count; ++i) {
        const int64_t open = start + static_cast<int64_t>(i) * 60000;
        const double close = 100.0 + std::sin(i * 0.2);
        ostringstream values;
        values << close;
        const double price = close;
        ostringstream hi;
        ostringstream lo;
        hi << price + 1.0;
        lo << price - 1.0;
        output << row(csvTimestamp(open), "1", values.str(), hi.str(), lo.str(), values.str())
               << '\n';
    }
}

int runExecutable(const filesystem::path& executable, const filesystem::path& inventory,
                  const filesystem::path& output, const string& jobs, const string& symbols) {
    const string arguments = " replay --inventory \"" + inventory.string() + "\" --out \"" +
                             output.string() + "\" --symbols " + symbols +
                             " --timeframes 1m --jobs " + jobs;
#if defined(_WIN32)
    const string command =
        "cmd.exe /S /C \"\"" + executable.string() + "\"" + arguments + "\"";
#else
    const string command = "\"" + executable.string() + "\"" + arguments;
#endif
    return system(command.c_str());
}

nlohmann::json deterministicRunManifest(nlohmann::json value) {
    value["cli_options"].erase("jobs");
    return value;
}

nlohmann::json deterministicReplayReport(nlohmann::json value) {
    value.erase("non_deterministic");
    return value;
}

void testInventoryAndCliDeterminism(const filesystem::path& testExecutable) {
    const auto unique = chrono::steady_clock::now().time_since_epoch().count();
    const filesystem::path temp =
        filesystem::temp_directory_path() / ("traidle_backtest_test_" + to_string(unique));
    const auto root = temp / "data";
    const auto inventoryPath = temp / "inventory.json";
    writeSyntheticCsv(root / "btcusdt" / "one_minute.csv", 20);
    writeSyntheticCsv(root / "ethusdt" / "one_minute.csv", 20);
    backtest::Inventory scanned = backtest::scanInventory(root);
    CHECK(scanned.symbols.size() == 2);
    CHECK(scanned.symbols[0].assetClass == "UNSET");
    CHECK(scanned.symbols[0].costClass == "UNSET");
    CHECK(scanned.symbols[0].volumeSemantics == "base_asset");
    const auto costs = readJson(filesystem::current_path() /
                                "strategies" / "catalog" / "costs.json");
    CHECK(!backtest::validateInventory(scanned, costs).empty());
    for (auto& symbol : scanned.symbols) {
        symbol.assetClass = "crypto";
        symbol.costClass = "binance_usd_m";
    }
    CHECK(backtest::validateInventory(scanned, costs).empty());
    backtest::writeInventory(scanned, inventoryPath);

    const auto exeDir = filesystem::absolute(testExecutable).parent_path();
#if defined(_WIN32)
    const auto replayExe = exeDir / "traidle_backtest.exe";
#else
    const auto replayExe = exeDir / "traidle_backtest";
#endif
    const auto outOne = temp / "jobs1";
    const auto outFour = temp / "jobs4";
    const auto outReverse = temp / "reverse";
    const int firstRun = runExecutable(replayExe, inventoryPath, outOne, "1", "BTCUSDT,ETHUSDT");
    const int parallelRun = runExecutable(replayExe, inventoryPath, outFour, "4", "ETHUSDT,BTCUSDT");
    const int reverseRun = runExecutable(replayExe, inventoryPath, outReverse, "1", "ETHUSDT,BTCUSDT");
    CHECK(firstRun == 0);
    CHECK(parallelRun == 0);
    CHECK(reverseRun == 0);
    if (firstRun != 0 || parallelRun != 0 || reverseRun != 0) {
        return;
    }

    const auto manifestOne = readJson(outOne / "run_manifest.json");
    const auto manifestFour = readJson(outFour / "run_manifest.json");
    const auto manifestReverse = readJson(outReverse / "run_manifest.json");
    CHECK(deterministicRunManifest(manifestOne) == deterministicRunManifest(manifestFour));
    CHECK(deterministicRunManifest(manifestOne) == deterministicRunManifest(manifestReverse));
    for (const auto& marketSymbol : {string("binance/BTCUSDT"), string("binance/ETHUSDT")}) {
        const auto reportOne = readJson(outOne / marketSymbol / "replay_report.json");
        const auto reportFour = readJson(outFour / marketSymbol / "replay_report.json");
        const auto reportReverse = readJson(outReverse / marketSymbol / "replay_report.json");
        CHECK(deterministicReplayReport(reportOne) == deterministicReplayReport(reportFour));
        CHECK(deterministicReplayReport(reportOne) == deterministicReplayReport(reportReverse));
        CHECK(reportOne["replay_digest"] == reportFour["replay_digest"]);
    }
    filesystem::remove_all(temp);
}

void testStoredFixtureEquivalence() {
    const auto base = filesystem::current_path() / "tests" / "data";
    const array<pair<string, string>, 2> fixtures{{
        {"binance_btcusdt_one_week.csv", "BTCUSDT"},
        {"capital_eurusd_one_week.csv", "EURUSD"},
    }};
    bool foundAny = false;
    for (const auto& fixture : fixtures) {
        const auto path = base / fixture.first;
        if (!filesystem::exists(path)) {
            cout << "SKIPPED stored-indicator fixture " << fixture.first
                 << ": file not present\n";
            continue;
        }
        foundAny = true;
        const auto* timeframe = backtest::findTimeframe("1w");
        const auto spec = candle_builder::intervalFromBinance(timeframe->binanceInterval).value();
        map<string, backtest::CsvReadResult> series;
        series.emplace("1w", backtest::readCsvFile(path, spec));
        const auto replay = backtest::replaySymbol(
            fixture.second, series, 4096, true,
            [](const backtest::ClosedCandleContext&) {});
        CHECK(replay.indicatorEquivalence.pass);
        for (const auto& column : replay.indicatorEquivalence.columns) {
            CHECK(column.blankMismatches == 0);
            CHECK(column.maxRelativeError <= 1e-8);
        }
    }
    if (!foundAny) {
        cout << "SKIPPED stored-indicator equivalence: tests/data fixtures are absent\n";
    }
}

}  // namespace

int main(int argc, char** argv) {
    testSha256();
    testTimeframesAndCloseTimes();
    testCsvReader();
    testSmcView();
    testHistoryStoreAndReplayOrder();
    testSplit();
    if (argc > 0) {
        testInventoryAndCliDeterminism(argv[0]);
    }
    testStoredFixtureEquivalence();
    cerr << "backtest_replay_test: " << gChecks << " checks, " << gFailures << " failures\n";
    return gFailures == 0 ? 0 : 1;
}
