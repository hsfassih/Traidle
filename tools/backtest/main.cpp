#include "src/inventory.h"
#include "src/replay.h"
#include "src/run_report.h"
#include "src/timeframes.h"
#include "src/split.h"
#include "src/sha256.h"

#include "utils/candle_builder.h"
#include "utils/pipeline_common.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace {

struct Arguments {
    std::string command;
    std::map<std::string, std::string> values;
    std::set<std::string> flags;
};

Arguments parseArguments(int argc, char** argv) {
    if (argc < 2) {
        throw std::invalid_argument("expected scan, validate, or replay subcommand");
    }
    Arguments arguments;
    arguments.command = argv[1];
    static const std::set<std::string> flagNames = {"--check-stored-indicators"};
    for (int i = 2; i < argc; ++i) {
        const std::string option = argv[i];
        if (option.rfind("--", 0) != 0) {
            throw std::invalid_argument("unexpected argument: " + option);
        }
        if (flagNames.count(option) != 0) {
            arguments.flags.insert(option);
            continue;
        }
        if (i + 1 >= argc) {
            throw std::invalid_argument("missing value for " + option);
        }
        if (!arguments.values.emplace(option, argv[++i]).second) {
            throw std::invalid_argument("option specified more than once: " + option);
        }
    }
    return arguments;
}

std::string requiredValue(const Arguments& arguments, const std::string& option) {
    const auto it = arguments.values.find(option);
    if (it == arguments.values.end() || it->second.empty()) {
        throw std::invalid_argument("required option missing: " + option);
    }
    return it->second;
}

size_t parsePositiveSize(const std::string& value, const std::string& option) {
    size_t parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc() || result.ptr != value.data() + value.size() || parsed == 0) {
        throw std::invalid_argument("invalid positive integer for " + option + ": " + value);
    }
    return parsed;
}

int64_t parseTimeValue(const std::string& value, const std::string& option) {
    int64_t millis = 0;
    const auto parsed =
        std::from_chars(value.data(), value.data() + value.size(), millis);
    if (parsed.ec == std::errc() && parsed.ptr == value.data() + value.size()) {
        return millis;
    }
    const auto timestampMillis = backtest::parseCsvTimestampUtc(value);
    if (!timestampMillis) {
        throw std::invalid_argument("invalid timestamp for " + option + ": " + value);
    }
    return *timestampMillis;
}

std::vector<std::string> splitCsv(const std::string& value) {
    std::vector<std::string> result;
    size_t start = 0;
    while (start <= value.size()) {
        const size_t comma = value.find(',', start);
        const size_t end = comma == std::string::npos ? value.size() : comma;
        const auto first = value.find_first_not_of(" \t\r\n", start);
        if (first != std::string::npos && first < end) {
            const auto last = value.find_last_not_of(" \t\r\n", end - 1);
            result.push_back(value.substr(first, last - first + 1));
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return result;
}

std::filesystem::path findRepositoryRoot() {
    std::filesystem::path current = std::filesystem::current_path();
    while (!current.empty()) {
        if (std::filesystem::is_regular_file(
                current / "strategies" / "catalog" / "costs.json")) {
            return current;
        }
        const auto parent = current.parent_path();
        if (parent == current) {
            break;
        }
        current = parent;
    }
    throw std::runtime_error("cannot locate repository catalog from current directory");
}

nlohmann::json readJson(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot read JSON file: " + path.string());
    }
    nlohmann::json document;
    input >> document;
    return document;
}

void printValidationErrors(const std::vector<std::string>& errors) {
    for (const auto& error : errors) {
        std::cerr << "validation error: " << error << '\n';
    }
}

int runScan(const Arguments& arguments) {
    const auto root = requiredValue(arguments, "--root");
    const auto output = requiredValue(arguments, "--out");
    backtest::writeInventory(backtest::scanInventory(root), output);
    return 0;
}

int runValidate(const Arguments& arguments, const std::filesystem::path& repositoryRoot) {
    const auto inventoryPath = requiredValue(arguments, "--inventory");
    const auto inventory = backtest::readInventory(inventoryPath);
    const auto costs = readJson(repositoryRoot / "strategies" / "catalog" / "costs.json");
    const auto errors = backtest::validateInventory(inventory, costs);
    if (!errors.empty()) {
        printValidationErrors(errors);
        return 1;
    }
    std::cout << "inventory valid: " << inventory.symbols.size() << " symbols\n";
    return 0;
}

std::vector<std::string> selectTimeframes(const Arguments& arguments) {
    std::vector<std::string> selected;
    const auto option = arguments.values.find("--timeframes");
    if (option == arguments.values.end()) {
        for (const auto& timeframe : backtest::timeframes()) {
            selected.emplace_back(timeframe.label);
        }
        return selected;
    }
    const auto requested = splitCsv(option->second);
    std::set<std::string> requestedSet;
    for (const auto& label : requested) {
        if (backtest::findTimeframe(label) == nullptr) {
            throw std::invalid_argument("unknown timeframe label: " + label);
        }
        requestedSet.insert(label);
    }
    for (const auto& timeframe : backtest::timeframes()) {
        if (requestedSet.count(std::string(timeframe.label)) != 0) {
            selected.emplace_back(timeframe.label);
        }
    }
    if (selected.empty()) {
        throw std::invalid_argument("--timeframes selected no catalog timeframes");
    }
    return selected;
}

int runReplay(const Arguments& arguments, const std::filesystem::path& repositoryRoot) {
    const std::filesystem::path inventoryPath = requiredValue(arguments, "--inventory");
    const std::filesystem::path outputRoot = requiredValue(arguments, "--out");
    backtest::Inventory inventory = backtest::readInventory(inventoryPath);
    const auto costs = readJson(repositoryRoot / "strategies" / "catalog" / "costs.json");
    const auto validationErrors = backtest::validateInventory(inventory, costs);
    if (!validationErrors.empty()) {
        printValidationErrors(validationErrors);
        return 1;
    }

    backtest::CliRunOptions options;
    options.inventoryName = inventoryPath.filename().generic_string();
    options.outputName = outputRoot.filename().generic_string();
    options.timeframes = selectTimeframes(arguments);
    options.jobs = 1;
    if (arguments.values.count("--jobs") != 0) {
        options.jobs = parsePositiveSize(arguments.values.at("--jobs"), "--jobs");
    }
    options.historyDepth = 4096;
    if (arguments.values.count("--history-depth") != 0) {
        options.historyDepth =
            parsePositiveSize(arguments.values.at("--history-depth"), "--history-depth");
    }
    options.checkStoredIndicators =
        arguments.flags.count("--check-stored-indicators") != 0;
    if (arguments.values.count("--start") != 0) {
        options.requestedStartMs = parseTimeValue(arguments.values.at("--start"), "--start");
    }
    if (arguments.values.count("--end") != 0) {
        options.requestedEndMs = parseTimeValue(arguments.values.at("--end"), "--end");
    }
    const auto gitCommit = arguments.values.find("--git-commit");
    const std::string gitCommitValue =
        gitCommit == arguments.values.end() ? "unknown" : gitCommit->second;

    std::set<std::string> requestedSymbols;
    const auto symbolsOption = arguments.values.find("--symbols");
    if (symbolsOption != arguments.values.end()) {
        for (const auto& symbol : splitCsv(symbolsOption->second)) {
            requestedSymbols.insert(pipeline::toUpper(symbol));
            options.symbols.push_back(pipeline::toUpper(symbol));
        }
    }
    std::vector<backtest::SymbolInventory> selectedSymbols;
    for (const auto& symbol : inventory.symbols) {
        if (requestedSymbols.empty() ||
            requestedSymbols.count(pipeline::toUpper(symbol.symbol)) != 0) {
            selectedSymbols.push_back(symbol);
        }
    }
    if (!requestedSymbols.empty()) {
        for (const auto& requested : requestedSymbols) {
            const bool found = std::any_of(
                selectedSymbols.begin(), selectedSymbols.end(),
                [&](const backtest::SymbolInventory& symbol) {
                    return pipeline::toUpper(symbol.symbol) == requested;
                });
            if (!found) {
                throw std::invalid_argument("requested symbol not in inventory: " + requested);
            }
        }
    }
    if (selectedSymbols.empty()) {
        throw std::invalid_argument("replay selected no symbols");
    }
    if (requestedSymbols.empty()) {
        for (const auto& symbol : selectedSymbols) {
            options.symbols.push_back(symbol.symbol);
        }
    }
    std::sort(options.symbols.begin(), options.symbols.end());
    options.symbols.erase(std::unique(options.symbols.begin(), options.symbols.end()),
                          options.symbols.end());
    std::sort(selectedSymbols.begin(), selectedSymbols.end(),
              [](const auto& left, const auto& right) {
                  return std::tie(left.market, left.symbol) <
                         std::tie(right.market, right.symbol);
              });

    std::vector<backtest::SymbolRunInfo> results(selectedSymbols.size());
    std::atomic<size_t> nextIndex{0};
    std::atomic<bool> failed{false};
    std::mutex exceptionMutex;
    std::exception_ptr failure;
    const size_t workerCount = std::min(options.jobs, selectedSymbols.size());
    std::vector<std::thread> workers;
    workers.reserve(workerCount);
    for (size_t worker = 0; worker < workerCount; ++worker) {
        workers.emplace_back([&] {
            while (!failed.load(std::memory_order_relaxed)) {
                const size_t index = nextIndex.fetch_add(1, std::memory_order_relaxed);
                if (index >= selectedSymbols.size()) {
                    return;
                }
                try {
                    const auto& symbol = selectedSymbols[index];
                    std::map<std::string, backtest::CsvReadResult> series;
                    backtest::SymbolRunInfo record;
                    record.market = symbol.market;
                    record.symbol = symbol;
                    for (const auto& timeframe : options.timeframes) {
                        const auto path =
                            backtest::csvPathFor(inventory, symbol, timeframe);
                        backtest::FileRunInfo fileInfo;
                        fileInfo.relativePath =
                            path.lexically_relative(inventory.root).generic_string();
                        if (!std::filesystem::exists(path)) {
                            fileInfo.missing = true;
                            record.files.emplace(timeframe, std::move(fileInfo));
                            continue;
                        }
                        fileInfo.sha256 = backtest::sha256File(path);
                        const auto* timeframeInfo = backtest::findTimeframe(timeframe);
                        const auto interval =
                            candle_builder::intervalFromBinance(timeframeInfo->binanceInterval);
                        if (!interval) {
                            throw std::runtime_error("no candle interval for " + timeframe);
                        }
                        auto csv = backtest::readCsvFile(path, *interval);
                        fileInfo.diagnostics = csv.diagnostics;
                        fileInfo.candles = csv.rows.size();
                        if (!csv.rows.empty()) {
                            fileInfo.firstOpenMs = csv.rows.front().bar.openMs;
                            fileInfo.lastOpenMs = csv.rows.back().bar.openMs;
                        }
                        series.emplace(timeframe, std::move(csv));
                        record.files.emplace(timeframe, std::move(fileInfo));
                    }
                    const auto replayStart = std::chrono::steady_clock::now();
                    record.replay = backtest::replaySymbol(
                        symbol.symbol, series, options.historyDepth,
                        options.checkStoredIndicators,
                        [](const backtest::ClosedCandleContext&) {});
                    const auto replayEnd = std::chrono::steady_clock::now();
                    const double elapsed =
                        std::chrono::duration<double>(replayEnd - replayStart).count();
                    record.candlesPerSecond =
                        elapsed > 0.0 ? record.replay.candles / elapsed : 0.0;
                    backtest::writeJsonFile(
                        outputRoot / symbol.market / symbol.symbol / "replay_report.json",
                        backtest::makeReplayReport(record, options.timeframes,
                                                   options.checkStoredIndicators));
                    results[index] = std::move(record);
                } catch (const std::exception&) {
                    failed.store(true, std::memory_order_relaxed);
                    std::lock_guard<std::mutex> lock(exceptionMutex);
                    if (!failure) {
                        failure = std::current_exception();
                    }
                }
            }
        });
    }
    for (auto& worker : workers) {
        worker.join();
    }
    if (failure) {
        std::rethrow_exception(failure);
    }

    int64_t earliestOpen = std::numeric_limits<int64_t>::max();
    int64_t latestClose = std::numeric_limits<int64_t>::min();
    for (const auto& record : results) {
        for (const auto& file : record.files) {
            if (!file.second.missing && file.second.firstOpenMs) {
                earliestOpen = std::min(earliestOpen, *file.second.firstOpenMs);
                const auto* timeframe = backtest::findTimeframe(file.first);
                const auto interval =
                    candle_builder::intervalFromBinance(timeframe->binanceInterval);
                latestClose = std::max(
                    latestClose,
                    candle_builder::bucketEnd(*interval, *file.second.lastOpenMs) - 1);
            }
        }
    }
    if (earliestOpen == std::numeric_limits<int64_t>::max() ||
        latestClose == std::numeric_limits<int64_t>::min()) {
        throw std::runtime_error("no valid CSV candles were found for selected symbols/timeframes");
    }
    const int64_t splitStart = options.requestedStartMs.value_or(earliestOpen);
    const int64_t splitEnd = options.requestedEndMs.value_or(latestClose);
    const auto split = backtest::computeGlobalSplit(splitStart, splitEnd);

    backtest::writeJsonFile(
        outputRoot / "run_manifest.json",
        backtest::makeRunManifest(repositoryRoot, inventory, results, options.timeframes,
                                  split, options, gitCommitValue));
    for (const auto& record : results) {
        std::cout << record.market << '/' << record.symbol.symbol << ": "
                  << record.replay.candles << " candles, " << record.replay.replayDigest
                  << ", " << record.candlesPerSecond << " candles/s\n";
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const Arguments arguments = parseArguments(argc, argv);
        const auto repositoryRoot = findRepositoryRoot();
        if (arguments.command == "scan") {
            return runScan(arguments);
        }
        if (arguments.command == "validate") {
            return runValidate(arguments, repositoryRoot);
        }
        if (arguments.command == "replay") {
            return runReplay(arguments, repositoryRoot);
        }
        throw std::invalid_argument("unknown subcommand: " + arguments.command);
    } catch (const std::exception& error) {
        std::cerr << "traidle_backtest: " << error.what() << '\n';
        return 1;
    }
}
