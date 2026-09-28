#pragma once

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

void set_num_threads(int num_threads = -1);

} // namespace CV
