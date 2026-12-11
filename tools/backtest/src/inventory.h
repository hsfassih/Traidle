#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace backtest {

struct SymbolInventory {
    std::string market;
    std::string symbol;
    std::string assetClass;
    std::string costClass;
    std::string dir;
    std::string volumeSemantics;
    std::map<std::string, std::string> files;
};

struct Inventory {
    std::string version = "1.0.0";
    std::filesystem::path root;
    std::vector<SymbolInventory> symbols;
};

Inventory readInventory(const std::filesystem::path& path);
void writeInventory(const Inventory& inventory, const std::filesystem::path& path);
Inventory scanInventory(const std::filesystem::path& root);
std::vector<std::string> validateInventory(const Inventory& inventory,
                                           const nlohmann::json& costs);
std::filesystem::path csvPathFor(const Inventory& inventory, const SymbolInventory& symbol,
                                 const std::string& timeframeLabel);
std::string defaultVolumeSemantics(const std::string& market);
nlohmann::json inventoryToJson(const Inventory& inventory);

}  // namespace backtest
