#include "inventory.h"

#include "timeframes.h"
#include "utils/pipeline_common.h"

#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>

namespace backtest {
namespace {

bool validMarket(const std::string& market) {
    return market == "binance" || market == "capital_com";
}

bool validAssetClass(const std::string& assetClass) {
    return assetClass == "crypto" || assetClass == "forex" || assetClass == "metals" ||
           assetClass == "indices";
}

std::string normalizedSymbol(std::string symbol) {
    return pipeline::toUpper(std::move(symbol));
}

std::string marketForDirectory(const std::filesystem::path& path) {
    const std::string parent = pipeline::toLower(path.parent_path().filename().string());
    if (parent == "binance" || parent == "capital_com") {
        return parent;
    }
    return "binance";
}

}  // namespace

std::string defaultVolumeSemantics(const std::string& market) {
    if (market == "capital_com") {
        return "tick_count";
    }
    return "base_asset";
}

nlohmann::json inventoryToJson(const Inventory& inventory) {
    nlohmann::json document;
    document["inventory_version"] = inventory.version;
    document["root"] = inventory.root.generic_string();
    document["symbols"] = nlohmann::json::array();
    for (const auto& symbol : inventory.symbols) {
        nlohmann::json item;
        item["market"] = symbol.market;
        item["symbol"] = symbol.symbol;
        item["asset_class"] = symbol.assetClass;
        item["cost_class"] = symbol.costClass;
        item["dir"] = symbol.dir;
        item["volume_semantics"] =
            symbol.volumeSemantics.empty() ? defaultVolumeSemantics(symbol.market)
                                           : symbol.volumeSemantics;
        if (!symbol.files.empty()) {
            item["files"] = symbol.files;
        }
        document["symbols"].push_back(std::move(item));
    }
    return document;
}

Inventory readInventory(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot read inventory: " + path.string());
    }
    nlohmann::json document;
    input >> document;
    if (!document.is_object() || !document.contains("symbols") ||
        !document["symbols"].is_array()) {
        throw std::runtime_error("inventory must contain a symbols array");
    }
    Inventory inventory;
    inventory.version = document.value("inventory_version", std::string("1.0.0"));
    inventory.root = document.value("root", std::string());
    if (inventory.root.is_relative()) {
        inventory.root = path.parent_path() / inventory.root;
    }
    for (const auto& item : document["symbols"]) {
        if (!item.is_object()) {
            throw std::runtime_error("inventory symbol must be an object");
        }
        SymbolInventory symbol;
        symbol.market = item.value("market", std::string());
        symbol.symbol = item.value("symbol", std::string());
        symbol.assetClass = item.value("asset_class", std::string("UNSET"));
        symbol.costClass = item.value("cost_class", std::string("UNSET"));
        symbol.dir = item.value("dir", pipeline::toLower(symbol.symbol));
        symbol.volumeSemantics = item.value("volume_semantics", std::string());
        if (item.contains("files")) {
            if (!item["files"].is_object()) {
                throw std::runtime_error("inventory files must be an object");
            }
            for (auto file = item["files"].begin(); file != item["files"].end(); ++file) {
                if (!file.value().is_string()) {
                    throw std::runtime_error("inventory timeframe file name must be a string");
                }
                symbol.files.emplace(file.key(), file.value().get<std::string>());
            }
        }
        if (symbol.volumeSemantics.empty()) {
            symbol.volumeSemantics = defaultVolumeSemantics(symbol.market);
        }
        inventory.symbols.push_back(std::move(symbol));
    }
    return inventory;
}

void writeInventory(const Inventory& inventory, const std::filesystem::path& path) {
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        throw std::runtime_error("cannot write inventory: " + path.string());
    }
    output << inventoryToJson(inventory).dump(2) << '\n';
    if (!output) {
        throw std::runtime_error("failed writing inventory: " + path.string());
    }
}

Inventory scanInventory(const std::filesystem::path& root) {
    if (!std::filesystem::is_directory(root)) {
        throw std::runtime_error("scan root is not a directory: " + root.string());
    }
    Inventory inventory;
    inventory.root = std::filesystem::absolute(root).lexically_normal();
    std::vector<std::filesystem::path> symbolDirectories;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (!entry.is_directory()) {
            continue;
        }
        const auto relative = entry.path().lexically_relative(root);
        if (relative.empty() ||
            (relative.has_parent_path() && relative.parent_path().has_parent_path())) {
            continue;
        }
        bool hasCsv = false;
        for (const auto& file : std::filesystem::directory_iterator(entry.path())) {
            if (file.is_regular_file() && file.path().extension() == ".csv") {
                hasCsv = true;
                break;
            }
        }
        if (hasCsv) {
            symbolDirectories.push_back(entry.path());
        }
    }
    std::sort(symbolDirectories.begin(), symbolDirectories.end());
    for (const auto& directory : symbolDirectories) {
        SymbolInventory symbol;
        symbol.market = marketForDirectory(directory);
        symbol.dir = pipeline::toLower(directory.filename().string());
        symbol.symbol = pipeline::toUpper(directory.filename().string());
        symbol.assetClass = "UNSET";
        symbol.costClass = "UNSET";
        symbol.volumeSemantics = defaultVolumeSemantics(symbol.market);
        for (const auto& timeframe : timeframes()) {
            const auto path = directory / timeframe.csvFilename;
            if (std::filesystem::is_regular_file(path)) {
                symbol.files.emplace(std::string(timeframe.label), timeframe.csvFilename);
            }
        }
        if (!symbol.files.empty()) {
            inventory.symbols.push_back(std::move(symbol));
        }
    }
    return inventory;
}

std::vector<std::string> validateInventory(const Inventory& inventory,
                                           const nlohmann::json& costs) {
    std::vector<std::string> errors;
    if (inventory.version != "1.0.0") {
        errors.push_back("unsupported inventory_version: " + inventory.version);
    }
    if (inventory.root.empty()) {
        errors.push_back("inventory root is empty");
    }
    std::set<std::string> knownCosts;
    knownCosts.insert("binance_usd_m");
    const auto capital = costs.find("capital_com");
    if (capital != costs.end() && capital->is_object()) {
        const auto spread = capital->find("round_trip_spread_bps");
        if (spread != capital->end() && spread->is_object()) {
            for (auto entry = spread->begin(); entry != spread->end(); ++entry) {
                knownCosts.insert(entry.key());
            }
        }
    }

    std::set<std::pair<std::string, std::string>> seen;
    for (size_t i = 0; i < inventory.symbols.size(); ++i) {
        const auto& symbol = inventory.symbols[i];
        const std::string prefix = "symbols[" + std::to_string(i) + "]";
        if (!validMarket(symbol.market)) {
            errors.push_back(prefix + " has unknown market: " + symbol.market);
        }
        if (!validAssetClass(symbol.assetClass)) {
            errors.push_back(prefix + " has unset or unknown asset_class: " + symbol.assetClass);
        }
        if (symbol.costClass == "UNSET" || knownCosts.count(symbol.costClass) == 0) {
            errors.push_back(prefix + " has unset or unknown cost_class: " + symbol.costClass);
        }
        if (symbol.symbol.empty()) {
            errors.push_back(prefix + " has an empty symbol");
        }
        const auto key = std::make_pair(symbol.market, normalizedSymbol(symbol.symbol));
        if (!seen.insert(key).second) {
            errors.push_back(prefix + " duplicates market/symbol pair: " + symbol.market + "/" +
                             symbol.symbol);
        }
        if (symbol.volumeSemantics != "base_asset" && symbol.volumeSemantics != "tick_count") {
            errors.push_back(prefix + " has unknown volume_semantics: " + symbol.volumeSemantics);
        }
        for (const auto& file : symbol.files) {
            if (findTimeframe(file.first) == nullptr) {
                errors.push_back(prefix + " has unknown timeframe file key: " + file.first);
            }
        }
    }
    return errors;
}

std::filesystem::path csvPathFor(const Inventory& inventory, const SymbolInventory& symbol,
                                 const std::string& timeframeLabel) {
    const auto* timeframe = findTimeframe(timeframeLabel);
    if (timeframe == nullptr) {
        throw std::invalid_argument("unsupported timeframe: " + timeframeLabel);
    }
    const auto configured = symbol.files.find(timeframeLabel);
    const std::string filename =
        configured == symbol.files.end() ? timeframe->csvFilename : configured->second;
    const auto marketPath = inventory.root / symbol.market / symbol.dir / filename;
    if (std::filesystem::exists(marketPath)) {
        return marketPath;
    }
    return inventory.root / symbol.dir / filename;
}

}  // namespace backtest
