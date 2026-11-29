#pragma once

// ==============================================================================
// engine/core/depth_backproject.h —— 深度图 → 点云反投影（相机内参数学）
//
// 定位（方案 §4.3 归属表「深度→点云反投影（相机内参数学）→ engine」、
//       §4.5「深度图经相机内参反投影成点云 PointCloud2；渲染归 ui、
//       内参反投影归 engine」）。
//
// 纯数学 + 纯数据：输入单通道浮点深度图（每像素 = 距离，米）与内参，
// 输出相机光学系点云。不依赖窗口/事件/ui，也不依赖 GL。
//
// 坐标口径（ROS 相机光学系，与 rviz 一致）：
//   +X 图像右、+Y 图像下、+Z 沿光轴向前；u = cx + fx * X/Z，v = cy + fy * Y/Z。
//   点云落在光学系；要放到 map/base_link 须由调用方再乘外参（本头不做）。
//
// 无效值：depth <= 0、非有限值、或 > max_range（>0 时生效）的像素跳过。
// ==============================================================================

#include <glm/glm.hpp>

#include <cmath>
#include <cstddef>
#include <vector>

namespace engine::core {

/// 相机内参（针孔模型，像素单位）
struct camera_intrinsics {
    float fx = 0.0f;   ///< 焦距 x（像素）
    float fy = 0.0f;   ///< 焦距 y（像素）
    float cx = 0.0f;   ///< 主点 x（像素）
    float cy = 0.0f;   ///< 主点 y（像素）
    int   width = 0;   ///< 图像宽（像素）
    int   height = 0;  ///< 图像高（像素）

    /// 有效内参判定（尺寸与焦距均为正）
    bool valid() const {
        return width > 0 && height > 0 && fx > 0.0f && fy > 0.0f;
    }
};

/// 单像素反投影：深度 z（米）→ 光学系点（米）
inline glm::vec3 backproject_pixel(const camera_intrinsics& k, int u, int v, float z) {
    const float x = (static_cast<float>(u) - k.cx) * z / k.fx;
    const float y = (static_cast<float>(v) - k.cy) * z / k.fy;
    return glm::vec3(x, y, z);
}

/// 深度图整帧反投影 → 点云（行主序，count = width * height）
/// @param depth      深度缓冲（行主序，米）
/// @param count      深度值个数（至少 width*height，超出部分忽略）
/// @param max_range  >0 时丢弃超过该距离的像素（噪声抑制）
/// @param stride_px  >1 时隔点采样（降密度），1 = 全像素
inline std::vector<glm::vec3> backproject_depth(const camera_intrinsics& k,
                                                const float* depth, size_t count,
                                                float max_range = 0.0f,
                                                int stride_px = 1) {
    std::vector<glm::vec3> out;
    if (!k.valid() || depth == nullptr) return out;
    if (stride_px < 1) stride_px = 1;

    const size_t need = static_cast<size_t>(k.width) * static_cast<size_t>(k.height);
    const size_t n = count < need ? count : need;
    out.reserve(n / static_cast<size_t>(stride_px * stride_px) + 1);

    for (int v = 0; v < k.height; v += stride_px) {
        for (int u = 0; u < k.width; u += stride_px) {
            const size_t idx = static_cast<size_t>(v) * k.width + u;
            if (idx >= n) break;
            const float z = depth[idx];
            if (!(z > 0.0f) || !std::isfinite(z)) continue;
            if (max_range > 0.0f && z > max_range) continue;
            out.push_back(backproject_pixel(k, u, v, z));
        }
    }
    return out;
}

} // namespace engine::core
