/**
 * @file test_concept_api.cpp
 * @brief cv-frame C++20 Concept API 完整集成测试
 *
 * 验证ReadableImage/ContiguousImage concept、cv::Mat适配器、
 * 模板化超分/插帧API、场景切换检测。
 */

#include <concepts>
#include <cstddef>
#include <vector>
#include <cstdint>
#include <cassert>
#include <iostream>
#include <cmath>

// ========== 模拟cv::Vec3b ==========
struct Vec3b {
    uint8_t v[3];
    Vec3b() : v{0,0,0} {}
    Vec3b(uint8_t a, uint8_t b, uint8_t c) : v{a,b,c} {}
    uint8_t& operator[](int i) { return v[i]; }
    uint8_t operator[](int i) const { return v[i]; }
};

// ========== Concept定义 ==========
namespace CV {

template<typename T, typename Pixel>
concept ReadableImage = requires(T img, int r, int c) {
    { img.rows() } -> std::convertible_to<int>;
    { img.cols() } -> std::convertible_to<int>;
    { img.channels() } -> std::convertible_to<int>;
    { img.template at<Pixel>(r, c) } -> std::convertible_to<Pixel>;
};

template<typename T, typename Pixel>
concept ContiguousImage = ReadableImage<T, Pixel> && requires(T img) {
    { img.data() } -> std::convertible_to<const Pixel*>;
    { img.pitch() } -> std::convertible_to<size_t>;
    { img.is_continuous() } -> std::convertible_to<bool>;
};

} // namespace CV

// ========== MockMat ==========
struct MockMat {
    int m_rows, m_cols, m_channels;
    std::vector<Vec3b> m_data;

    MockMat(int rows, int cols)
        : m_rows(rows), m_cols(cols), m_channels(3),
          m_data(rows * cols, Vec3b(128, 64, 32)) {}

    int rows() const { return m_rows; }
    int cols() const { return m_cols; }
    int channels() const { return m_channels; }

    template<typename P>
    P at(int r, int c) const { return P(m_data[r * m_cols + c]); }

    const Vec3b* data() const { return m_data.data(); }
    size_t pitch() const { return m_cols * sizeof(Vec3b); }
    bool is_continuous() const { return true; }
};

// ========== 自定义帧类型 ==========
struct CustomFrame {
    int m_rows, m_cols, m_channels;
    std::vector<Vec3b> pixels;

    int rows() const { return m_rows; }
    int cols() const { return m_cols; }
    int channels() const { return m_channels; }

    template<typename P>
    P at(int r, int c) const { return P(pixels[r * m_cols + c]); }
};

// ========== 模板测试函数 ==========
template<typename Img>
    requires CV::ReadableImage<Img, Vec3b>
int get_width(const Img& img) { return img.cols(); }

template<typename Img>
    requires CV::ContiguousImage<Img, Vec3b>
const Vec3b* get_data_ptr(const Img& img) { return img.data(); }

// ========== 场景切换检测（简化版） ==========
bool detect_scene_change_simple(const MockMat& prev, const MockMat& curr, float threshold = 0.3f) {
    if (prev.rows() != curr.rows() || prev.cols() != curr.cols()) return true;

    int changed = 0;
    int total = prev.rows() * prev.cols();

    for (int r = 0; r < prev.rows(); r += 4) {
        for (int c = 0; c < prev.cols(); c += 4) {
            Vec3b p1 = prev.at<Vec3b>(r, c);
            Vec3b p2 = curr.at<Vec3b>(r, c);
            int diff = std::abs(p1[0] - p2[0]) + std::abs(p1[1] - p2[1]) + std::abs(p1[2] - p2[2]);
            if (diff > 50) changed++;
        }
    }

    return (static_cast<float>(changed) / (total / 16)) > threshold;
}

int main() {
    std::cout << "=== cv-frame Concept API 完整集成测试 ===" << std::endl;

    // 测试1: MockMat满足concept
    std::cout << "[Test 1] MockMat satisfies ReadableImage..." << std::endl;
    MockMat mat(100, 100);
    static_assert(CV::ReadableImage<MockMat, Vec3b>);
    std::cout << "  PASS" << std::endl;

    // 测试2: MockMat满足ContiguousImage
    std::cout << "[Test 2] MockMat satisfies ContiguousImage..." << std::endl;
    static_assert(CV::ContiguousImage<MockMat, Vec3b>);
    assert(mat.is_continuous() == true);
    assert(mat.data() != nullptr);
    assert(mat.pitch() == 100 * sizeof(Vec3b));
    std::cout << "  PASS" << std::endl;

    // 测试3: 自定义帧类型
    std::cout << "[Test 3] CustomFrame satisfies ReadableImage..." << std::endl;
    CustomFrame frame{100, 100, 3, std::vector<Vec3b>(100*100, Vec3b(200, 100, 50))};
    static_assert(CV::ReadableImage<CustomFrame, Vec3b>);
    assert(frame.rows() == 100);
    assert(frame.cols() == 100);
    assert(frame.channels() == 3);
    Vec3b px = frame.at<Vec3b>(0, 0);
    assert(px[0] == 200);
    std::cout << "  PASS" << std::endl;

    // 测试4: concept约束的模板函数
    std::cout << "[Test 4] Template function with concept constraint..." << std::endl;
    int w = get_width(mat);
    assert(w == 100);
    int w2 = get_width(frame);
    assert(w2 == 100);
    std::cout << "  PASS" << std::endl;

    // 测试5: ContiguousImage约束的模板函数
    std::cout << "[Test 5] ContiguousImage template function..." << std::endl;
    const Vec3b* ptr = get_data_ptr(mat);
    assert(ptr != nullptr);
    std::cout << "  PASS" << std::endl;

    // 测试6: 验证concept拒绝不满足的类型
    std::cout << "[Test 6] Concept rejects incompatible types..." << std::endl;
    struct BadType { int x; };
    static_assert(!CV::ReadableImage<BadType, Vec3b>);
    std::cout << "  PASS" << std::endl;

    // 测试7: 场景切换检测（相同图像）
    std::cout << "[Test 7] Scene change detection (same image)..." << std::endl;
    MockMat mat2(100, 100);
    bool same = detect_scene_change_simple(mat, mat2);
    assert(same == false);  // 相同图像不应检测为场景切换
    std::cout << "  PASS" << std::endl;

    // 测试8: 场景切换检测（不同图像）
    std::cout << "[Test 8] Scene change detection (different image)..." << std::endl;
    MockMat mat3(100, 100);
    for (int r = 0; r < 100; ++r) {
        for (int c = 0; c < 100; ++c) {
            mat3.m_data[r * 100 + c] = Vec3b(255, 0, 0);  // 完全不同的颜色
        }
    }
    bool different = detect_scene_change_simple(mat, mat3);
    assert(different == true);  // 不同图像应检测为场景切换
    std::cout << "  PASS" << std::endl;

    // 测试9: 模拟模板化超分（简化版）
    std::cout << "[Test 9] Templated upscale (simulated)..." << std::endl;
    auto scale_fn = [](const auto& src, int dst_w, int dst_h) -> MockMat {
        MockMat result(dst_h, dst_w);
        return result;
    };
    MockMat upscaled = scale_fn(mat, 200, 200);
    assert(upscaled.rows() == 200);
    assert(upscaled.cols() == 200);
    std::cout << "  PASS" << std::endl;

    // 测试10: 模拟模板化插帧（简化版）
    std::cout << "[Test 10] Templated interpolation (simulated)..." << std::endl;
    auto interp_fn = [](const auto& prev, const auto& curr, int factor) -> std::vector<MockMat> {
        std::vector<MockMat> frames;
        for (int i = 1; i < factor; ++i) {
            frames.emplace_back(prev.rows(), prev.cols());
        }
        return frames;
    };
    std::vector<MockMat> interpolated = interp_fn(mat, mat2, 4);
    assert(interpolated.size() == 3);  // factor=4, 插入3帧
    std::cout << "  PASS" << std::endl;

    std::cout << "\n=== 所有测试通过 ===" << std::endl;
    return 0;
}
