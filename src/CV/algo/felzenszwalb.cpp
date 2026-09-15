#include "CV/algo/felzenszwalb.h"

#include <opencv2/opencv.hpp>
#include <vector>
#include <set>
#include <unordered_set>
#include <execution>
#include <algorithm>

#include "message/print.hpp"

namespace CV::algo {

using ResultMat = mylib::result<cv::Mat, cv_error>;
using ResultMats = mylib::result<std::vector<cv::Mat>, cv_error>;

// 内部结构：并查集（Union-Find）
struct Universe {
    std::vector<int> parent;
    std::vector<int> size;
    std::vector<float> threshold;  // Int(C) + k / |C|
    int num_sets;

    Universe() : num_sets(0) {}

    void init(int n, float k) {
        parent.resize(n);
        size.resize(n);
        threshold.resize(n);
        num_sets = n;
        for (int i = 0; i < n; ++i) {
            parent[i] = i;
            size[i] = 1;
            threshold[i] = k;  // 初始 Int=0, 所以 0 + k/1 = k
        }
    }

    int find(int x) {
        int root = x;
        while (parent[root] != root)
            root = parent[root];
        // 路径压缩
        while (parent[x] != root) {
            int next = parent[x];
            parent[x] = root;
            x = next;
        }
        return root;
    }

    void join(int a, int b, float edge_w, float k) {
        if (a == b) return;
        if (size[a] < size[b]) std::swap(a, b);
        parent[b] = a;
        size[a] += size[b];
        // 新区域的 Int(C) = edge_w（因为边按升序处理）
        threshold[a] = edge_w + k / static_cast<float>(size[a]);
        num_sets--;
    }
};

// 内部结构：Vec3b 比较器（用于 std::set）
struct Vec3bCompare {
    bool operator()(const cv::Vec3b& a, const cv::Vec3b& b) const {
        if (a[0] != b[0]) return a[0] < b[0];
        if (a[1] != b[1]) return a[1] < b[1];
        return a[2] < b[2];
    }
};

// ========== felzenszwalb ==========

ResultMat felzenszwalb(
    const cv::Mat& img,
    float sigma,
    float k,
    int min_size,
    bool colored)
{
    // 输入检查
    if (img.empty() || img.channels() != 3) {
        print(MES::_err, "<felzenszwalb> 输入图像为空，或通道不为3");
        return ResultMat::failure(cv_error::empty_input);
    }

    cv::Mat image;
    if (img.type() == CV_8UC3) {
        img.convertTo(image, CV_32F); // 转为 float [0,255]
    }
    else if (img.type() == CV_32FC3) {
        image = img.clone();
    }
    else {
        print(MES::_err, "<felzenszwalb> 输入图像格式不正确！");
        return ResultMat::failure(cv_error::invalid_param);
    }

    int height = image.rows;
    int width = image.cols;
    int N = height * width;

    k = k * k;

    // 高斯模糊（预处理）
    cv::GaussianBlur(image, image, cv::Size(0, 0), sigma, sigma);

    // 构建边界
    std::vector<Edge> edges;
    edges.reserve(N * 2);

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int idx = y * width + x;

            // 右邻居
            if (x + 1 < width) {
                float w = color_distance(get_pixel(image, y, x), get_pixel(image, y, x + 1));
                edges.emplace_back(idx, idx + 1, w);
            }

            // 下邻居
            if (y + 1 < height) {
                float w = color_distance(get_pixel(image, y, x), get_pixel(image, y + 1, x));
                edges.emplace_back(idx, idx + width, w);
            }
        }
    }

    // 按权重升序排序
    std::sort(std::execution::par_unseq, edges.begin(), edges.end());

    // 初始化并查集
    Universe u;
    u.init(N, k);

    // 贪心合并
    int a, b, c;
    for (const auto& e : edges) {
        a = u.find(e.a);
        b = u.find(e.b);
        if (a != b) {
            c = (u.threshold[a] < u.threshold[b]) ? u.threshold[a] : u.threshold[b];
            if (e.weight <= c) {
                u.join(a, b, e.weight, k);
            }
        }
    }

    // 后处理：移除过小区域（强制合并到邻居）
    for (const auto& e : edges) {
        a = u.find(e.a);
        b = u.find(e.b);
        if (a != b && (u.size[a] < min_size || u.size[b] < min_size)) {
            u.join(a, b, e.weight, k);
        }
    }

    // 构建 label 图（将根节点映射为连续 ID）
    std::vector<int> root_to_label(N, -1);
    int label_count = 0;
    cv::Mat labels(height, width, CV_32S);

    for (int i = 0; i < N; ++i) {
        int root = u.find(i);
        if (root_to_label[root] == -1) {
            root_to_label[root] = label_count++;
        }
        int y = i / width;
        int x = i % width;
        labels.at<int>(y, x) = root_to_label[root];
    }

    if (colored) {
        cv::Mat colored_img(height, width, CV_8UC3);
        cv::RNG rng(12345); // 固定种子，保证每次颜色一致

        for (int seg_id = 0; seg_id < label_count; ++seg_id) {
            cv::Scalar color(
                rng.uniform(0, 256), // Blue
                rng.uniform(0, 256), // Green
                rng.uniform(0, 256)  // Red
            );
            colored_img.setTo(color, labels == seg_id);
        }

        return ResultMat::success(colored_img);
    }

    return ResultMat::success(labels);
}

// ========== get_mats_from_labels ==========

ResultMats get_mats_from_labels(
    const cv::Mat& image, const cv::Mat& labels)
{
    if (labels.empty() || image.empty() || labels.size() != image.size()) {
        print(MES::_err, "<get_mats_from_labels> 输入图像或标签图为空，或尺寸不匹配！");
        return ResultMats::failure(cv_error::empty_input);
    }

    // 确保 labels 是 CV_32SC1 或 CV_8UC1 类型
    if (labels.type() != CV_32SC1 && labels.type() != CV_8UC1) {
        print(MES::_err, "<get_mats_from_labels> 标签图类型必须是 CV_32SC1 或 CV_8UC1");
        return ResultMats::failure(cv_error::invalid_param);
    }

    // 获取所有唯一的标签 ID（使用 unordered_set 替代 O(n²) 的线性查找）
    std::unordered_set<int> seen;
    std::vector<int> unique_labels;
    for (cv::MatConstIterator_<int> it = labels.begin<int>(), end = labels.end<int>();
         it != end; ++it) {
        if (seen.insert(*it).second) {
            unique_labels.push_back(*it);
        }
    }

    std::vector<cv::Mat> mats;
    for (int label : unique_labels) {
        cv::Mat mask = (labels == label);

        std::vector<cv::Point> points;
        cv::findNonZero(mask, points);
        if (points.empty()) continue;

        cv::Rect bbox = cv::boundingRect(points);
        cv::Mat cropped = image(bbox).clone();
        mats.push_back(cropped);
    }

    return ResultMats::success(std::move(mats));
}

// ========== get_mats_from_colored ==========

ResultMats get_mats_from_colored(
    const cv::Mat& image, const cv::Mat& colored)
{
    if (colored.empty() || image.empty() || colored.size() != image.size()) {
        print(MES::_err, "<get_mats_from_colored> 输入图像或彩色图为空，或尺寸不匹配！");
        return ResultMats::failure(cv_error::empty_input);
    }

    // 确保 colored 是 CV_8UC3
    cv::Mat colored_8u;
    if (colored.type() == CV_8UC3) {
        colored_8u = colored;
    }
    else {
        colored.convertTo(colored_8u, CV_8UC3);
    }

    // 收集所有唯一颜色
    std::set<cv::Vec3b, Vec3bCompare> unique_colors;
    for (int y = 0; y < colored_8u.rows; ++y) {
        const cv::Vec3b* row = colored_8u.ptr<cv::Vec3b>(y);
        for (int x = 0; x < colored_8u.cols; ++x) {
            unique_colors.insert(row[x]);
        }
    }

    std::vector<cv::Mat> mats;
    mats.reserve(unique_colors.size());

    for (const cv::Vec3b& color : unique_colors) {
        // 构建掩码：逐通道比较
        std::vector<cv::Mat> channels;
        cv::split(colored_8u, channels);
        cv::Mat mask_b = (channels[0] == color[0]);
        cv::Mat mask_g = (channels[1] == color[1]);
        cv::Mat mask_r = (channels[2] == color[2]);
        cv::Mat mask = mask_b & mask_g & mask_r;

        std::vector<cv::Point> points;
        cv::findNonZero(mask, points);
        if (points.empty()) continue;

        cv::Rect bbox = cv::boundingRect(points);
        cv::Mat cropped = image(bbox).clone();
        mats.push_back(cropped);
    }

    return ResultMats::success(std::move(mats));
}

} // namespace CV::algo
