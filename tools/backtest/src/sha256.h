#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace backtest {

class Sha256 {
public:
    Sha256();
    void update(const void* data, size_t size);
    std::array<uint8_t, 32> finish();
    std::string hexDigest();

private:
    void transform(const uint8_t* block);

    std::array<uint32_t, 8> state_;
    std::array<uint8_t, 64> buffer_{};
    uint64_t bitCount_ = 0;
    size_t bufferSize_ = 0;
    bool finished_ = false;
    std::array<uint8_t, 32> digest_{};
};

std::string sha256Bytes(const void* data, size_t size);
std::string sha256Bytes(const std::string& data);
std::string sha256File(const std::filesystem::path& path);

}  // namespace backtest
