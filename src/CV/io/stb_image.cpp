// stb_image IO 工具实现
//
// 仅在本编译单元展开 stb_image 实现，其余文件直接 include 头文件即可。

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include "CV/io/stb_image.h"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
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
    // stb_image_write 未引入，暂不实现保存
    return mylib::result<bool, cv_error>::failure(
        cv_error::platform_unsupported, "save_image 需要 stb_image_write 支持（尚未集成）");
}

} // namespace CV::io
