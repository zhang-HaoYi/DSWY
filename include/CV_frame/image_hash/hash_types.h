#pragma once

#include <cstdint>
#include <vector>
#include <string>
#include "../../id/uid.hpp"

namespace CV::image_hash {

    using hash_value = uint64_t;

    enum class hash_type : uint8_t {
        average = 0,
        difference = 1,
        perceptual = 2,
        color_hist = 3
    };

    struct hash_entry {
        uid::UID uid;
        hash_value ahash = 0;
        hash_value dhash = 0;
        hash_value phash = 0;
        hash_value chash = 0;
    };

    struct search_result {
        uid::UID uid;
        double score = 0.0;
    };

    struct combined_hash {
        hash_value ahash = 0;
        hash_value dhash = 0;
        hash_value phash = 0;
        hash_value chash = 0;
    };

    inline hash_value get_hash(const hash_entry& e, hash_type type) {
        switch (type) {
            case hash_type::average:   return e.ahash;
            case hash_type::difference: return e.dhash;
            case hash_type::perceptual: return e.phash;
            case hash_type::color_hist: return e.chash;
            default: return 0;
        }
    }

    inline void set_hash(hash_entry& e, hash_type type, hash_value v) {
        switch (type) {
            case hash_type::average:   e.ahash = v; break;
            case hash_type::difference: e.dhash = v; break;
            case hash_type::perceptual: e.phash = v; break;
            case hash_type::color_hist: e.chash = v; break;
            default: break;
        }
    }

} // namespace CV::image_hash
