/// @file dswy_data.cpp
/// @brief DSWY 数据结构的辅助实现

#include "parser/dswy/dswy_data.h"

namespace parser::dswy {

segmentation segmentation::make_polygon(std::vector<std::vector<double>> polys) {
    segmentation seg;
    seg.kind = segmentation_kind::polygon;
    seg.polygons = std::move(polys);
    return seg;
}

segmentation segmentation::make_rle_string(std::vector<int> size, std::string counts) {
    segmentation seg;
    seg.kind = segmentation_kind::rle;
    seg.rle_size = std::move(size);
    seg.rle_counts_string = std::move(counts);
    seg.rle_counts_is_string = true;
    return seg;
}

segmentation segmentation::make_rle_array(std::vector<int> size, std::vector<int> counts) {
    segmentation seg;
    seg.kind = segmentation_kind::rle;
    seg.rle_size = std::move(size);
    seg.rle_counts_array = std::move(counts);
    seg.rle_counts_is_string = false;
    return seg;
}

bool effective_protect(const annotation& ann, const dataset& data) {
    if (ann.has_protect) {
        return ann.protect;
    }
    for (const auto& cat : data.categories) {
        if (cat.id == ann.category_id) {
            return cat.protected_flag;
        }
    }
    return false;
}

} // namespace parser::dswy
