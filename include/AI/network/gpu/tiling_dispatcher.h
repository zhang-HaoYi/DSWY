// tiling_dispatcher.h - 统一分块调度器（大图保护）
//
// 为所有 GPU 算子提供统一的元素分块方案：单次 dispatch 的元素数超过
// max_per_tile（默认 16M）时按空间维切分，防止大图（高分辨率输入 /
// im2col 显存放大 K² 倍）导致 GPU 超时（TDR）或单次 dispatch 过大。
//
// 设计约定：
// - 分块按连续空间维（batch*OH*OW 展平）切分；batch 维保留整块
//   （batch>1 时由调用方传 plane_alignment = OH*OW，中间块的边界对齐到整张图，
//   避免跨 batch 图的分块拼接歧义；batch=1 无跨图风险，可纯连续切分）
// - 每个块 {offset, count} 可独立作为一次 dispatch 的全局偏移与元素数，
//   shader 内以 global_id + offset 定位全局元素，天然支持拼接一致性。

#pragma once

#include <cstdint>
#include <vector>
#include <algorithm>

namespace AI::network::gpu {

// 分块计划：单次 dispatch 的 [offset, offset+count) 元素区间
struct tile_plan {
    uint32_t offset = 0;
    uint32_t count = 0;
};

// 按连续空间维切分 total_elements，每块 ≤ max_per_tile（默认 16M 元素）。
// 对齐版本：plane_alignment > 1 时，中间块的 count 向下对齐到 plane 整数倍，
// 使 batch 维（每张图 OH*OW 元素）保留整块；最后一个块允许携带余数。
inline std::vector<tile_plan> plan_tiles(
    uint64_t total_elements,
    uint32_t max_per_tile,
    uint32_t plane_alignment = 1u) {

    std::vector<tile_plan> tiles;
    if (total_elements == 0) return tiles;

    const uint64_t align = std::max<uint64_t>(1ull, plane_alignment);
    // max_per_tile 向下对齐到 plane 整数倍（至少一个 plane），
    // 保证中间块不会在半张图处切开
    uint64_t tile_size = std::max<uint64_t>(
        align, (static_cast<uint64_t>(max_per_tile) / align) * align);

    uint64_t offset = 0;
    while (offset < total_elements) {
        uint64_t count = std::min<uint64_t>(tile_size, total_elements - offset);
        // 非末尾块：若 count 落在 plane 中间（非整数倍），收缩到 plane 边界，
        // 余量并入下一块；末尾块保留余数
        if (offset + count < total_elements) {
            uint64_t aligned = (count / align) * align;
            if (aligned > 0) count = aligned;
        }
        tiles.push_back({static_cast<uint32_t>(offset), static_cast<uint32_t>(count)});
        offset += count;
        if (count == 0) break;  // 防御：不可推进时终止，避免死循环
    }
    return tiles;
}

} // namespace AI::network::gpu
