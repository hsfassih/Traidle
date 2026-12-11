#pragma once

#include "inventory.h"
#include "replay.h"
#include "split.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace backtest {

struct FileRunInfo {
    bool missing = false;
    std::string relativePath;
    std::string sha256;
    CsvDiagnostics diagnostics;
    uint64_t candles = 0;
    std::optional<int64_t> firstOpenMs;
    std::optional<int64_t> lastOpenMs;
};

struct SymbolRunInfo {
    std::string market;
    SymbolInventory symbol;
    std::map<std::string, FileRunInfo> files;
    ReplayResult replay;
    double candlesPerSecond = 0.0;
};

struct CliRunOptions {
    std::string inventoryName;
    std::string outputName;
    std::vector<std::string> symbols;
    std::vector<std::string> timeframes;
    size_t jobs = 1;
    size_t historyDepth = 4096;
    bool checkStoredIndicators = false;
    std::optional<int64_t> requestedStartMs;
    std::optional<int64_t> requestedEndMs;
};

nlohmann::json makeReplayReport(const SymbolRunInfo& symbol,
                               const std::vector<std::string>& selectedTimeframes,
                               bool checkStoredIndicators);
nlohmann::json makeRunManifest(const std::filesystem::path& repositoryRoot,
                               const Inventory& inventory,
                               const std::vector<SymbolRunInfo>& symbols,
                               const std::vector<std::string>& selectedTimeframes,
                               const GlobalSplit& split,
                               const CliRunOptions& options,
                               const std::string& gitCommit);
void writeJsonFile(const std::filesystem::path& path, const nlohmann::json& document);

}  // namespace backtest
