#pragma once

#include <bitset>
#include <algorithm>
#include "hash_types.h"

namespace CV::image_hash {

    inline int hamming_distance(hash_value h1, hash_value h2) {
        return static_cast<int>(std::bitset<64>(h1 ^ h2).count());
    }

    inline double similarity(hash_value h1, hash_value h2) {
        return 1.0 - hamming_distance(h1, h2) / 64.0;
    }

    inline int combined_distance(const combined_hash& h1, const combined_hash& h2) {
        return hamming_distance(h1.ahash, h2.ahash)
             + hamming_distance(h1.dhash, h2.dhash)
             + hamming_distance(h1.phash, h2.phash)
             + hamming_distance(h1.chash, h2.chash);
    }

    inline double combined_similarity(const combined_hash& h1, const combined_hash& h2) {
        return 1.0 - combined_distance(h1, h2) / 256.0;
    }

} // namespace CV::image_hash
