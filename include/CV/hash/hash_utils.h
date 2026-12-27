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


#include <bitset>
#include <algorithm>
#include "hash_types.h"

namespace CV::hash {

    inline int hamming_distance(hash_value h1, hash_value h2) {
        return static_cast<int>(std::bitset<64>(h1 ^ h2).count());
    }

    inline double similarity(hash_value h1, hash_value h2) {
        return 1.0 - hamming_distance(h1, h2) / 64.0;
    }

    inline int combined_distance(const CombinedHash& h1, const CombinedHash& h2) {
        return hamming_distance(h1.ahash, h2.ahash)
             + hamming_distance(h1.dhash, h2.dhash)
             + hamming_distance(h1.phash, h2.phash)
             + hamming_distance(h1.chash, h2.chash);
    }

    inline double combined_similarity(const CombinedHash& h1, const CombinedHash& h2) {
        return 1.0 - combined_distance(h1, h2) / 256.0;
    }

} // namespace CV::hash
