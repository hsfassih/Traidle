#include "run_report.h"

#include "sha256.h"
#include "timeframes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace backtest {
namespace {

constexpr std::array<const char*, kStoredIndicatorCount> kIndicatorNames = {
    "sma",          "ema",      "macd_line", "macd_signal", "macd_histogram",
    "rsi",          "stoch_k",  "stoch_d",   "bb_middle",   "bb_upper",
    "bb_lower",     "atr",      "vwap",      "obv"};

nlohmann::json diagnosticsJson(const CsvDiagnostics& diagnostics) {
    return nlohmann::json{
        {"physical_lines", diagnostics.physicalLines},
        {"accepted_rows", diagnostics.acceptedRows},
        {"header_skipped", diagnostics.headerSkipped},
        {"wrong_width", diagnostics.wrongWidth},
        {"bad_timestamp", diagnostics.badTimestamp},
        {"non_numeric_required_field", diagnostics.nonNumericRequiredField},
        {"invalid_ohlc", diagnostics.invalidOhlc},
        {"negative_volume", diagnostics.negativeVolume},
        {"duplicate_timestamp", diagnostics.duplicateTimestamp},
        {"out_of_order", diagnostics.outOfOrder},
        {"misaligned_open", diagnostics.misalignedOpen},
        {"legacy_row_width", diagnostics.legacyRowWidth},
        {"missing_candle_gaps", diagnostics.missingCandleGaps},
        {"largest_gap_ms", diagnostics.largestGapMs}};
}

nlohmann::json equivalenceJson(const IndicatorEquivalence& equivalence) {
    nlohmann::json columns = nlohmann::json::object();
    for (size_t i = 0; i < kIndicatorNames.size(); ++i) {
        columns[kIndicatorNames[i]] = {
            {"max_relative_error", equivalence.columns[i].maxRelativeError},
            {"blank_mismatches", equivalence.columns[i].blankMismatches}};
    }
    return nlohmann::json{{"pass", equivalence.pass}, {"columns", std::move(columns)}};
}

nlohmann::json timeframeInventory(const SymbolRunInfo& symbol,
                                 const std::vector<std::string>& selectedTimeframes) {
    nlohmann::json entries = nlohmann::json::array();
    for (const auto& label : selectedTimeframes) {
        nlohmann::json entry{{"timeframe", label}};
        const auto file = symbol.files.find(label);
        if (file == symbol.files.end()) {
            entry["file_status"] = "missing";
            entry["candle_count"] = 0;
        } else {
            entry["file_status"] = file->second.missing ? "missing" : "loaded";
            entry["file"] = file->second.relativePath;
            entry["candle_count"] = file->second.candles;
            entry["diagnostics"] = diagnosticsJson(file->second.diagnostics);
            if (file->second.firstOpenMs) {
                entry["first_open_ms"] = *file->second.firstOpenMs;
                entry["last_open_ms"] = *file->second.lastOpenMs;
            }
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}



nlohmann::json optionsJson(const CliRunOptions& options) {
    std::vector<std::string> selectedSymbols = options.symbols;
    std::sort(selectedSymbols.begin(), selectedSymbols.end());
    nlohmann::json symbols = selectedSymbols;
    nlohmann::json frames = options.timeframes;
    return nlohmann::json{
        {"inventory", std::filesystem::path(options.inventoryName).filename().generic_string()},
        {"symbols", std::move(symbols)},
        {"timeframes", std::move(frames)},
        {"jobs", options.jobs},
        {"history_depth", options.historyDepth},
        {"check_stored_indicators", options.checkStoredIndicators},
        {"start_ms", options.requestedStartMs ? nlohmann::json(*options.requestedStartMs)
                                               : nlohmann::json(nullptr)},
        {"end_ms", options.requestedEndMs ? nlohmann::json(*options.requestedEndMs)
                                           : nlohmann::json(nullptr)}};
}

}  // namespace

nlohmann::json makeReplayReport(const SymbolRunInfo& symbol,
                               const std::vector<std::string>& selectedTimeframes,
                               bool checkStoredIndicators) {
    nlohmann::json fileReports = nlohmann::json::object();
    for (const auto& timeframe : selectedTimeframes) {
        const auto file = symbol.files.find(timeframe);
        if (file == symbol.files.end()) {
            fileReports[timeframe] = {{"status", "missing"}, {"candle_count", 0}};
            continue;
        }
        fileReports[timeframe] = {
            {"status", file->second.missing ? "missing" : "loaded"},
            {"file", file->second.relativePath},
            {"sha256", file->second.sha256},
            {"candle_count", file->second.candles},
            {"diagnostics", diagnosticsJson(file->second.diagnostics)},
            {"first_open_ms", file->second.firstOpenMs ? nlohmann::json(*file->second.firstOpenMs)
                                                        : nlohmann::json(nullptr)},
            {"last_open_ms", file->second.lastOpenMs ? nlohmann::json(*file->second.lastOpenMs)
                                                      : nlohmann::json(nullptr)}};
    }
    nlohmann::json timeframeStats = nlohmann::json::array();
    for (const auto& timeframe : symbol.replay.timeframes) {
        timeframeStats.push_back(
            {{"timeframe", timeframe.timeframe},
             {"candles", timeframe.candles},
             {"first_open_ms", timeframe.candles ? nlohmann::json(timeframe.firstOpenMs)
                                                 : nlohmann::json(nullptr)},
             {"last_open_ms", timeframe.candles ? nlohmann::json(timeframe.lastOpenMs)
                                                : nlohmann::json(nullptr)},
             {"swings", timeframe.swings},
             {"fvgs", timeframe.fvgs},
             {"order_blocks", timeframe.orderBlocks},
             {"structural_events", timeframe.structuralEvents},
             {"bos", timeframe.bos},
             {"choch", timeframe.choch}});
    }
    nlohmann::json equivalence = nullptr;
    if (checkStoredIndicators) {
        equivalence = equivalenceJson(symbol.replay.indicatorEquivalence);
    }
    return nlohmann::json{
        {"market", symbol.market},
        {"symbol", symbol.symbol.symbol},
        {"asset_class", symbol.symbol.assetClass},
        {"cost_class", symbol.symbol.costClass},
        {"reader", std::move(fileReports)},
        {"timeframes", std::move(timeframeStats)},
        {"indicator_equivalence", std::move(equivalence)},
        {"replay_digest", symbol.replay.replayDigest},
        {"non_deterministic",
         {{"candles_per_second", std::round(symbol.candlesPerSecond * 1000.0) / 1000.0}}}};
}

nlohmann::json makeRunManifest(const std::filesystem::path& repositoryRoot,
                               const Inventory& inventory,
                               const std::vector<SymbolRunInfo>& symbols,
                               const std::vector<std::string>& selectedTimeframes,
                               const GlobalSplit& split,
                               const CliRunOptions& options,
                               const std::string& gitCommit) {
    const auto catalogPath = repositoryRoot / "strategies" / "catalog";
    const std::array<std::pair<const char*, const char*>, 4> inputs = {{
        {"costs.json", "costs.json"},
        {"backtest_constants.json", "backtest_constants.json"},
        {"constants.json", "constants.json"},
        {"strategy_manifest.json", "strategy_manifest.json"},
    }};
    nlohmann::json configHashes = nlohmann::json::object();
    for (const auto& item : inputs) {
        configHashes[item.first] = sha256File(catalogPath / item.second);
    }
    nlohmann::json csvHashes = nlohmann::json::object();
    nlohmann::json inventorySymbols = nlohmann::json::array();
    nlohmann::json lateHistory = nlohmann::json::array();
    for (const auto& symbol : symbols) {
        nlohmann::json symbolData{
            {"market", symbol.market},
            {"symbol", symbol.symbol.symbol},
            {"asset_class", symbol.symbol.assetClass},
            {"cost_class", symbol.symbol.costClass},
            {"dir", symbol.symbol.dir},
            {"volume_semantics", symbol.symbol.volumeSemantics},
            {"timeframes", timeframeInventory(symbol, selectedTimeframes)}};
        inventorySymbols.push_back(std::move(symbolData));
        for (const auto& file : symbol.files) {
            if (!file.second.missing && !file.second.sha256.empty()) {
                csvHashes[file.second.relativePath] = file.second.sha256;
                if (file.second.firstOpenMs && *file.second.firstOpenMs > split.startMs) {
                    lateHistory.push_back(
                        {{"market", symbol.market},
                         {"symbol", symbol.symbol.symbol},
                         {"timeframe", file.first},
                         {"first_open_ms", *file.second.firstOpenMs}});
                }
            }
        }
    }
    nlohmann::json embargo = nlohmann::json::object();
    for (const auto& timeframe : selectedTimeframes) {
        embargo[timeframe] = embargoFormula(timeframe);
    }
    nlohmann::json digestOptions = optionsJson(options);
    digestOptions.erase("jobs");
    nlohmann::json runInputs{
        {"config_hashes", configHashes},
        {"csv_hashes", csvHashes},
        {"inventory_symbols", inventorySymbols},
        {"selected_timeframes", selectedTimeframes},
        {"options", std::move(digestOptions)}};
    const std::string runId = sha256Bytes(runInputs.dump());

    nlohmann::json engineConstants = nlohmann::json::array({
        {{"name", "kDisplacementMultiplier"}, {"value", 1.5},
         {"source", "src/smc-ict/fair_value_gaps.h"}},
        {{"name", "rolling_body_window"}, {"value", 20},
         {"source", "src/smc-ict/smc_engine.h"}},
        {{"name", "kEqualLevelAtrMultiplier"}, {"value", 0.1},
         {"source", "src/smc-ict/liquidity.h"}},
        {{"name", "kBprRecencyWindowCandles"}, {"value", 10},
         {"source", "src/smc-ict/fair_value_gaps.h"}},
        {{"name", "kMinRejectionWickFraction"}, {"value", 0.33},
         {"source", "src/smc-ict/order_blocks.h"}},
        {{"name", "kLookbackCandles"}, {"value", 64},
         {"source", "src/smc-ict/order_blocks.h"}},
        {{"name", "kMaxActive"}, {"value", 512},
         {"source", "src/smc-ict/fair_value_gaps.h"}},
        {{"name", "kMaxActive"}, {"value", 256},
         {"source", "src/smc-ict/order_blocks.h"}}});
    return nlohmann::json{
        {"run_id", runId},
        {"git_commit", gitCommit.empty() ? "unknown" : gitCommit},
        {"spec_version", "1.1.0"},
        {"hashes", {{"configuration", std::move(configHashes)}, {"csv_files", std::move(csvHashes)}}},
        {"engine_constants", std::move(engineConstants)},
        {"inventory_root", "<inventory-root>"},
        {"inventory", std::move(inventorySymbols)},
        {"cli_options", optionsJson(options)},
        {"global_split",
         {{"assumption", "70/15/15 calendar-time fractions"},
          {"start_ms", split.startMs},
          {"train_end_ms", split.trainEndMs},
          {"validation_end_ms", split.validationEndMs},
          {"end_ms", split.endMs},
          {"fractions", split.fractions},
          {"embargo_formula_by_timeframe", std::move(embargo)},
          {"symbols_starting_after_train_start", std::move(lateHistory)}}}};
}

void writeJsonFile(const std::filesystem::path& path, const nlohmann::json& document) {
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        throw std::runtime_error("cannot write JSON file: " + path.string());
    }
    output << document.dump(2) << '\n';
    if (!output) {
        throw std::runtime_error("failed writing JSON file: " + path.string());
    }
}

}  // namespace backtest
