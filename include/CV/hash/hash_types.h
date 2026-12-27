#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include <cstdint>
#include <vector>
#include <string>
#include "../../id/uid.hpp"

namespace CV::hash {

    using hash_value = uint64_t;

    enum class hash_type : uint8_t {
        average = 0,
        difference = 1,
        perceptual = 2,
        color_hist = 3
    };

    struct HashEntry {
        uid::UID uid;
        hash_value ahash = 0;
        hash_value dhash = 0;
        hash_value phash = 0;
        hash_value chash = 0;
    };

    struct SearchResult {
        uid::UID uid;
        double score = 0.0;
    };

    struct CombinedHash {
        hash_value ahash = 0;
        hash_value dhash = 0;
        hash_value phash = 0;
        hash_value chash = 0;
    };

    inline hash_value get_hash(const HashEntry& e, hash_type type) {
        switch (type) {
            case hash_type::average:   return e.ahash;
            case hash_type::difference: return e.dhash;
            case hash_type::perceptual: return e.phash;
            case hash_type::color_hist: return e.chash;
            default: return 0;
        }
    }

    inline void set_hash(HashEntry& e, hash_type type, hash_value v) {
        switch (type) {
            case hash_type::average:   e.ahash = v; break;
            case hash_type::difference: e.dhash = v; break;
            case hash_type::perceptual: e.phash = v; break;
            case hash_type::color_hist: e.chash = v; break;
            default: break;
        }
    }

} // namespace CV::hash
