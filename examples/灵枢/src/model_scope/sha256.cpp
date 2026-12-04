/**
 * @file sha256.cpp
 * @brief SHA-256 最小实现（FIPS 180-4，自包含无外部依赖）
 */

#include "model_scope/sha256.h"

#include <array>
#include <cstring>
#include <fstream>

namespace lingshu {
namespace {

constexpr std::array<uint32_t, 64> k_round_constants = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

inline uint32_t rotate_right(uint32_t value, unsigned bits) {
    return (value >> bits) | (value << (32 - bits));
}

inline void append_hex(std::string& out, uint32_t word) {
    static const char k_hex_digits[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4) {
        out.push_back(k_hex_digits[(word >> shift) & 0xF]);
    }
}

/// 流式 SHA-256 核心：update 任意长度字节流，finalize 输出小写十六进制
struct Sha256Stream {
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    uint8_t carry[64];
    std::size_t carry_len = 0;
    uint64_t total_bytes = 0;

    Sha256Stream() {
        std::memset(carry, 0, sizeof(carry));
    }

    void process_block(const uint8_t* block) {
        uint32_t w[64];
        for (unsigned i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   (static_cast<uint32_t>(block[i * 4 + 3]));
        }
        for (unsigned i = 16; i < 64; ++i) {
            const uint32_t s0 = rotate_right(w[i - 15], 7) ^ rotate_right(w[i - 15], 18) ^
                                (w[i - 15] >> 3);
            const uint32_t s1 = rotate_right(w[i - 2], 17) ^ rotate_right(w[i - 2], 19) ^
                                (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (unsigned i = 0; i < 64; ++i) {
            const uint32_t s1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = hh + s1 + ch + k_round_constants[i] + w[i];
            const uint32_t s0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = s0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }

    void update(const uint8_t* data, std::size_t length) {
        total_bytes += length;
        std::size_t offset = 0;
        if (carry_len > 0) {
            const std::size_t need = 64 - carry_len;
            const std::size_t take = length < need ? length : need;
            std::memcpy(carry + carry_len, data, take);
            carry_len += take;
            offset += take;
            if (carry_len == 64) {
                process_block(carry);
                carry_len = 0;
            }
        }
        while (offset + 64 <= length) {
            process_block(data + offset);
            offset += 64;
        }
        if (offset < length) {
            carry_len = length - offset;
            std::memcpy(carry, data + offset, carry_len);
        }
    }

    std::string finalize_hex() {
        const uint64_t total_bits = total_bytes * 8;
        // 尾块填充：0x80 + 零 + 64 位总比特数；放不下则多补一个块（FIPS 180-4）
        uint8_t tail[128];
        std::memset(tail, 0, sizeof(tail));
        std::memcpy(tail, carry, carry_len);
        tail[carry_len] = 0x80;
        const std::size_t padded_len = (carry_len + 1 <= 56) ? 64 : 128;
        for (int i = 0; i < 8; ++i) {
            tail[padded_len - 8 + i] = static_cast<uint8_t>((total_bits >> (56 - i * 8)) & 0xFF);
        }
        for (std::size_t offset = 0; offset < padded_len; offset += 64) {
            process_block(tail + offset);
        }
        std::string hex;
        hex.reserve(64);
        for (const uint32_t word : h) {
            append_hex(hex, word);
        }
        return hex;
    }
};

} // namespace

std::string sha256_hex_data(const void* data, std::size_t length, bool& ok) {
    ok = true;
    Sha256Stream stream;
    stream.update(static_cast<const uint8_t*>(data), length);
    return stream.finalize_hex();
}

std::string sha256_hex_file(const std::filesystem::path& path, bool& ok) {
    ok = false;
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return std::string();
    }
    Sha256Stream stream;
    uint8_t buf[8192];
    for (;;) {
        in.read(reinterpret_cast<char*>(buf), static_cast<std::streamsize>(sizeof(buf)));
        const std::size_t got = static_cast<std::size_t>(in.gcount());
        if (got > 0) {
            stream.update(buf, got);
        }
        if (in.eof() || in.bad() || got == 0) {
            break;
        }
    }
    if (in.bad()) {
        return std::string();
    }
    ok = true;
    return stream.finalize_hex();
}

bool sha256_matches(const std::string& actual_hex, const std::string& expected_hex) {
    if (expected_hex.empty()) {
        return true;  // 无期望值：跳过校验
    }
    const auto lower = [](const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (const char c : s) {
            out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
        }
        return out;
    };
    return lower(actual_hex) == lower(expected_hex);
}

} // namespace lingshu
