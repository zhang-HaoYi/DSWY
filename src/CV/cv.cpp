#include "CV/cv.h"
#include <opencv2/core.hpp>

namespace CV {

void set_num_threads(int num_threads) {
    if (num_threads <= 0 || num_threads >= cv::getNumberOfCPUs()) {
        cv::setNumThreads(cv::getNumberOfCPUs());
    } else {
        cv::setNumThreads(num_threads);
    }
}

} // namespace CV
