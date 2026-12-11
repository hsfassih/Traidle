#include "sha256.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace backtest {
namespace {

constexpr std::array<uint32_t, 64> kRound = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
    0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
    0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
    0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
    0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2,
};

uint32_t rotateRight(uint32_t value, uint32_t shift) {
    return (value >> shift) | (value << (32 - shift));
}

uint32_t readBigEndian(const uint8_t* bytes) {
    return (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
           (static_cast<uint32_t>(bytes[2]) << 8) | static_cast<uint32_t>(bytes[3]);
}

}  // namespace

Sha256::Sha256()
    : state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
             0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19} {}

void Sha256::transform(const uint8_t* block) {
    std::array<uint32_t, 64> words{};
    for (size_t i = 0; i < 16; ++i) {
        words[i] = readBigEndian(block + i * 4);
    }
    for (size_t i = 16; i < words.size(); ++i) {
        const uint32_t s0 =
            rotateRight(words[i - 15], 7) ^ rotateRight(words[i - 15], 18) ^ (words[i - 15] >> 3);
        const uint32_t s1 =
            rotateRight(words[i - 2], 17) ^ rotateRight(words[i - 2], 19) ^ (words[i - 2] >> 10);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }

    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    uint32_t f = state_[5];
    uint32_t g = state_[6];
    uint32_t h = state_[7];
    for (size_t i = 0; i < words.size(); ++i) {
        const uint32_t sum1 = rotateRight(e, 6) ^ rotateRight(e, 11) ^ rotateRight(e, 25);
        const uint32_t choose = (e & f) ^ (~e & g);
        const uint32_t temp1 = h + sum1 + choose + kRound[i] + words[i];
        const uint32_t sum0 = rotateRight(a, 2) ^ rotateRight(a, 13) ^ rotateRight(a, 22);
        const uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = sum0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256::update(const void* data, size_t size) {
    if (finished_) {
        throw std::logic_error("SHA-256 update after finish");
    }
    const auto* bytes = static_cast<const uint8_t*>(data);
    bitCount_ += static_cast<uint64_t>(size) * 8;
    while (size != 0) {
        const size_t copied = std::min(size, buffer_.size() - bufferSize_);
        std::copy(bytes, bytes + copied, buffer_.begin() + bufferSize_);
        bytes += copied;
        size -= copied;
        bufferSize_ += copied;
        if (bufferSize_ == buffer_.size()) {
            transform(buffer_.data());
            bufferSize_ = 0;
        }
    }
}

std::array<uint8_t, 32> Sha256::finish() {
    if (finished_) {
        return digest_;
    }
    const uint64_t originalBitCount = bitCount_;
    buffer_[bufferSize_++] = 0x80;
    if (bufferSize_ > 56) {
        std::fill(buffer_.begin() + bufferSize_, buffer_.end(), 0);
        transform(buffer_.data());
        bufferSize_ = 0;
    }
    std::fill(buffer_.begin() + bufferSize_, buffer_.begin() + 56, 0);
    for (size_t i = 0; i < 8; ++i) {
        buffer_[63 - i] = static_cast<uint8_t>(originalBitCount >> (i * 8));
    }
    transform(buffer_.data());
    for (size_t i = 0; i < state_.size(); ++i) {
        digest_[i * 4] = static_cast<uint8_t>(state_[i] >> 24);
        digest_[i * 4 + 1] = static_cast<uint8_t>(state_[i] >> 16);
        digest_[i * 4 + 2] = static_cast<uint8_t>(state_[i] >> 8);
        digest_[i * 4 + 3] = static_cast<uint8_t>(state_[i]);
    }
    finished_ = true;
    return digest_;
}

std::string Sha256::hexDigest() {
    static constexpr char kHex[] = "0123456789abcdef";
    const auto digest = finish();
    std::string result;
    result.reserve(digest.size() * 2);
    for (const uint8_t byte : digest) {
        result.push_back(kHex[byte >> 4]);
        result.push_back(kHex[byte & 0x0f]);
    }
    return result;
}

std::string sha256Bytes(const void* data, size_t size) {
    Sha256 hash;
    hash.update(data, size);
    return hash.hexDigest();
}

std::string sha256Bytes(const std::string& data) {
    return sha256Bytes(data.data(), data.size());
}

std::string sha256File(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("cannot read file for SHA-256: " + path.string());
    }
    Sha256 hash;
    std::array<char, 65536> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count > 0) {
            hash.update(buffer.data(), static_cast<size_t>(count));
        }
    }
    if (!input.eof()) {
        throw std::runtime_error("failed while hashing file: " + path.string());
    }
    return hash.hexDigest();
}

}  // namespace backtest
