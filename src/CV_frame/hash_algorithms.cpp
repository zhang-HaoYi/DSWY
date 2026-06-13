#include "CV_frame/image_hash/hash_algorithms.h"

namespace CV::image_hash {

hash_value average_hash(const cv::Mat& image) {
    cv::Mat gray, resized;
    if (image.channels() > 1)
        cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
    else
        gray = image;
    cv::resize(gray, resized, cv::Size(8, 8));

    double mean = cv::mean(resized)[0];
    hash_value hash = 0;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            if (resized.at<uchar>(y, x) >= mean)
                hash |= (hash_value(1) << (y * 8 + x));
    return hash;
}

hash_value difference_hash(const cv::Mat& image) {
    cv::Mat gray, resized;
    if (image.channels() > 1)
        cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
    else
        gray = image;
    cv::resize(gray, resized, cv::Size(9, 8));

    hash_value hash = 0;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            if (resized.at<uchar>(y, x) > resized.at<uchar>(y, x + 1))
                hash |= (hash_value(1) << (y * 8 + x));
    return hash;
}

hash_value perceptual_hash(const cv::Mat& image) {
    cv::Mat gray, resized, float_img;
    if (image.channels() > 1)
        cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
    else
        gray = image;
    cv::resize(gray, resized, cv::Size(32, 32));
    resized.convertTo(float_img, CV_32F);

    cv::Mat dct;
    cv::dct(float_img, dct);

    cv::Rect roi(0, 0, 8, 8);
    cv::Mat low_freq = dct(roi);

    double mean = cv::mean(low_freq)[0];
    hash_value hash = 0;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            if (low_freq.at<float>(y, x) > mean)
                hash |= (hash_value(1) << (y * 8 + x));
    return hash;
}

hash_value color_hist_hash(const cv::Mat& image) {
    cv::Mat bgr;
    if (image.channels() == 1)
        cv::cvtColor(image, bgr, cv::COLOR_GRAY2BGR);
    else
        bgr = image;

    int histSize = 16;
    float range[] = {0, 256};
    const float* histRange = {range};
    std::vector<cv::Mat> channels;
    cv::split(bgr, channels);

    cv::Mat b_hist, g_hist, r_hist;
    cv::calcHist(&channels[0], 1, 0, cv::Mat(), b_hist, 1, &histSize, &histRange);
    cv::calcHist(&channels[1], 1, 0, cv::Mat(), g_hist, 1, &histSize, &histRange);
    cv::calcHist(&channels[2], 1, 0, cv::Mat(), r_hist, 1, &histSize, &histRange);

    cv::normalize(b_hist, b_hist, 0, 15, cv::NORM_MINMAX);
    cv::normalize(g_hist, g_hist, 0, 15, cv::NORM_MINMAX);
    cv::normalize(r_hist, r_hist, 0, 15, cv::NORM_MINMAX);

    hash_value hash = 0;
    int pos = 0;
    for (int i = 0; i < 16; ++i) {
        uchar bv = static_cast<uchar>(b_hist.at<float>(i));
        uchar gv = static_cast<uchar>(g_hist.at<float>(i));
        uchar rv = static_cast<uchar>(r_hist.at<float>(i));
        hash |= (hash_value(bv) << pos);
        hash |= (hash_value(gv) << (pos + 16));
        hash |= (hash_value(rv) << (pos + 32));
        pos += 3;
    }
    return hash;
}

combined_hash compute_all(const cv::Mat& image) {
    auto& pool = thread::get_pool();
    auto f1 = pool.submit([](const cv::Mat& img) { return average_hash(img); }, image);
    auto f2 = pool.submit([](const cv::Mat& img) { return difference_hash(img); }, image);
    auto f3 = pool.submit([](const cv::Mat& img) { return perceptual_hash(img); }, image);
    auto f4 = pool.submit([](const cv::Mat& img) { return color_hist_hash(img); }, image);
    return {f1.get(), f2.get(), f3.get(), f4.get()};
}

} // namespace CV::image_hash
