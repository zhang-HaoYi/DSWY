// hash.cpp - FNV-1a 64 位确定性散列实现

#include "AI/neural_network/v3/ir/hash.h"

namespace AI::neural_network::v3 {

namespace {
constexpr std::uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;
}  // namespace

std::uint64_t fnv1a64(std::string_view data) noexcept {
    std::uint64_t h = kFnvOffsetBasis;
    for (unsigned char c : data) {
        h ^= static_cast<std::uint64_t>(c);
        h *= kFnvPrime;
    }
    return h;
}

std::string fnv1a64_hex(std::string_view data) {
    static const char* kHex = "0123456789abcdef";
    std::uint64_t h = fnv1a64(data);
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = kHex[h & 0xF];
        h >>= 4;
    }
    return out;
}

}  // namespace AI::neural_network::v3
