#pragma once
#include <opencv2/core.hpp>

namespace CV {

inline int cuda_device_count() {
#ifdef CV_VERSION_MAJOR
    // OpenCV CUDA 需要 opencv_cuda 模块
    return 0;
#else
    return 0;
#endif
}

void set_num_threads(int num_threads = -1);

} // namespace CV
