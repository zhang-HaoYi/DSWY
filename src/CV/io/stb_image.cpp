// stb_image IO 工具实现
//
// 仅在本编译单元展开 stb_image 实现，其余文件直接 include 头文件即可。

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

// stb_image_write 实现仅在本编译单元展开
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "CV/io/stb_image.h"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>
#include <string>
#include <cstring>

namespace CV::io {

mylib::result<cv::Mat, cv_error> load_image(
    const std::filesystem::path& path, int desired_channels)
{
    // stb_image 使用 UTF-8 路径；Windows 下用 stbi_convert_wchar_to_utf8 或直接 narrow
    std::string path_str = path.string();
    if (path_str.empty()) {
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::invalid_param, "路径为空");
    }

    int w = 0, h = 0, channels = 0;
    // desired_channels: stbi_load 的 req_comp 参数
    //   0 = 不强制转换，返回原始通道数
    //   3 = 强制 RGB
    //   4 = 强制 RGBA
    unsigned char* data = stbi_load(path_str.c_str(), &w, &h, &channels, desired_channels);
    if (!data) {
        std::string err = stbi_failure_reason() ? stbi_failure_reason() : "未知错误";
        return mylib::result<cv::Mat, cv_error>::failure(
            cv_error::io_failure, "加载图片失败: " + path_str + " (" + err + ")");
    }

    // stb_image 输出始终是 RGB/RGBA（无 BGR 约定）
    // OpenCV 默认是 BGR，需要通道翻转
    int actual_channels = (desired_channels > 0) ? desired_channels : channels;
    int cv_type = CV_8UC(actual_channels);

    // 直接从 stbi 数据创建 cv::Mat（行连续，stb_image 按行存储）
    cv::Mat mat(h, w, cv_type, data, cv::Mat::AUTO_STEP);

    // 复制一份数据，然后释放 stbi 原始缓冲
    // （也可以用自定义 deleter 避免拷贝，但为了简单和安全性，选择拷贝）
    cv::Mat result = mat.clone();
    stbi_image_free(data);

    // RGB → BGR（stb_image 输出是 RGB，OpenCV 期望 BGR）
    if (actual_channels == 3) {
        cv::cvtColor(result, result, cv::COLOR_RGB2BGR);
    } else if (actual_channels == 4) {
        cv::cvtColor(result, result, cv::COLOR_RGBA2BGRA);
    }

    return mylib::result<cv::Mat, cv_error>::success(std::move(result));
}

mylib::result<bool, cv_error> save_image(
    const cv::Mat& image, const std::filesystem::path& path)
{
    // 输入校验：空 Mat 直接拒绝
    if (image.empty()) {
        return mylib::result<bool, cv_error>::failure(
            cv_error::empty_input, "保存图片失败: 输入 Mat 为空");
    }
    // 仅支持 3/4 通道（BGR/BGRA）
    if (image.channels() != 3 && image.channels() != 4) {
        return mylib::result<bool, cv_error>::failure(
            cv_error::invalid_param,
            "保存图片失败: 仅支持 3/4 通道, 实际通道数 " + std::to_string(image.channels()));
    }

    // 解析扩展名（不区分大小写），分发到对应的 stbi_write 函数
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".bmp") {
        return mylib::result<bool, cv_error>::failure(
            cv_error::invalid_param,
            "保存图片失败: 不支持的格式 \"" + ext + "\"（仅支持 png/jpg/jpeg/bmp）");
    }

    std::string path_str = path.string();
    if (path_str.empty()) {
        return mylib::result<bool, cv_error>::failure(
            cv_error::invalid_param, "保存图片失败: 路径为空");
    }

    // 先确保父目录存在
    std::filesystem::path parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return mylib::result<bool, cv_error>::failure(
                cv_error::io_failure,
                "保存图片失败: 创建目录 " + parent.string() + " 失败 (" + ec.message() + ")");
        }
    }

    // 统一转为 8 位深度（非 8U 时做饱和转换）
    cv::Mat converted;
    if (image.depth() != CV_8U) {
        image.convertTo(converted, CV_MAKETYPE(CV_8U, image.channels()));
    } else {
        converted = image;
    }

    // stbi_write 期望 RGB/RGBA 内存布局；OpenCV 是 BGR/BGRA，需要通道翻转
    cv::Mat rgb;
    if (converted.channels() == 3) {
        cv::cvtColor(converted, rgb, cv::COLOR_BGR2RGB);
    } else {
        cv::cvtColor(converted, rgb, cv::COLOR_BGRA2RGBA);
    }
    // jpg/bmp 要求内存线性连续；cvtColor 输出本身连续，这里兜底确认
    cv::Mat contiguous = rgb.isContinuous() ? rgb : rgb.clone();

    const int w = contiguous.cols;
    const int h = contiguous.rows;
    const int comp = contiguous.channels();
    const unsigned char* data = contiguous.ptr<unsigned char>();
    const int stride = static_cast<int>(contiguous.step); // 每行字节数

    int ok = 0;
    if (ext == ".png") {
        ok = stbi_write_png(path_str.c_str(), w, h, comp, data, stride);
    } else if (ext == ".bmp") {
        ok = stbi_write_bmp(path_str.c_str(), w, h, comp, data);
    } else { // .jpg / .jpeg，质量固定 95
        ok = stbi_write_jpg(path_str.c_str(), w, h, comp, data, 95);
    }

    if (!ok) {
        return mylib::result<bool, cv_error>::failure(
            cv_error::io_failure, "保存图片失败: " + path_str);
    }
    return mylib::result<bool, cv_error>::success(true);
}

} // namespace CV::io
