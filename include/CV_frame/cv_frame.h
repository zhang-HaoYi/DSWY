#pragma once

#include<opencv2/opencv.hpp>
#include <opencv2/core/cuda.hpp>

#include "image_scaling.h"
#include "frame_interpolation.h"
#include "image_hash/image_hash.h"
#include "gpu/gpu.h"

namespace CV {
	inline int cuda_devices = cv::cuda::getCudaEnabledDeviceCount();

	inline void set_num_threads(int numThreads = -1) {
		if (numThreads <= -1 || numThreads >= cv::getNumberOfCPUs()) {
			cv::setNumThreads(cv::getNumberOfCPUs());
			return;
		}
		cv::setNumThreads(numThreads);
	}
}
