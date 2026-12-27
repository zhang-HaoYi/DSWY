#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


// 子模块
#include "concepts/image_concepts.h"
#include "scaling/image_scaling.h"
#include "interpolation/frame_interpolation.h"
#include "interpolation/scene_change_detect.h"
#include "hash/hash_types.h"
#include "hash/hash_database.h"
#include "hash/hash_library.h"
#include "algo/felzenszwalb.h"
#include "io/stb_image.h"
#include "plot/plot.h"
#include "camera/rgb_camera.h"
#include "error.h"

namespace CV {

inline int cuda_device_count() {
    return 0;
}

DSWY_API void set_num_threads(int num_threads = -1);

} // namespace CV
