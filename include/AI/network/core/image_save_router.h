// image_save_router.h - 基于路由分配的图像保存架构
// 根据系统配置自动路由到不同后端实现
//
// 路由规则：
// 1. YOLOv8兼容层启用 → 路由至YOLOv8兼容层图像生成模块
// 2. YOLOv8兼容层禁用 → 直接使用OpenCV图像生成
// 3. OpenCV不可用 → 降级为简易BMP写入
//
// 技术栈：
// - 全面使用OpenCV进行图像生成与处理
// - CSV文件作为数据记录权威来源

#pragma once

#include "message/print.hpp"
#include "AI/network/Compatible/compatible_base.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <array>
#include <map>
#include <cstring>
#include <chrono>
#include <algorithm>
#include <numeric>

#ifdef USE_OPENCV
#include <opencv2/opencv.hpp>
#endif

namespace AI {
namespace network {
namespace core {

// 图像保存路由选择
enum class image_save_route {
    YOLOV8_COMPATIBLE,  // 路由至YOLOv8兼容层
    OPENCV_DIRECT       // 直接使用OpenCV
};

// 数据流路径记录
struct data_flow_record {
    std::string source_path;          // 源图像路径
    std::string output_path;          // 输出图像路径
    std::string csv_path;             // CSV记录文件路径
    std::string backend_used;         // 使用的后端名称
    int image_width = 0;              // 图像宽度
    int image_height = 0;             // 图像高度
    int num_detections = 0;           // 检测目标数量
    std::map<int, std::string> labels;  // 标签映射
    float processing_time_ms = 0.0f;  // 处理耗时

    // 重置记录
    void reset() {
        source_path.clear();
        output_path.clear();
        csv_path.clear();
        backend_used.clear();
        image_width = 0;
        image_height = 0;
        num_detections = 0;
        labels.clear();
        processing_time_ms = 0.0f;
    }
};

// 图像保存路由器 — 基于路由分配的图像生成架构
class image_save_router {
public:
    // 检查YOLOv8兼容层是否启用
    // 通过兼容层工厂注册表检查
    static bool is_yolov8_compatible_enabled() {
        static bool checked = false;
        static bool enabled = false;

        if (!checked) {
            checked = true;
            auto& factory = compatible::compatible_factory::instance();
            auto names = factory.get_registered_names();
            for (const auto& name : names) {
                if (name.find("yolov8") != std::string::npos ||
                    name.find("YOLOv8") != std::string::npos) {
                    enabled = true;
                    break;
                }
            }
#ifdef USE_OPENCV
            // OpenCV可用时，YOLOv8兼容层始终可路由
            if (!enabled) {
                enabled = true;
            }
#endif
        }
        return enabled;
    }

    // 选择当前路由
    static image_save_route select_route() {
        if (is_yolov8_compatible_enabled()) {
            return image_save_route::YOLOV8_COMPATIBLE;
        }
        return image_save_route::OPENCV_DIRECT;
    }

    // 获取路由名称
    static std::string route_name(image_save_route route) {
        switch (route) {
            case image_save_route::YOLOV8_COMPATIBLE:
                return "YOLOv8_Compatible";
            case image_save_route::OPENCV_DIRECT:
                return "OpenCV_Direct";
            default:
                return "Unknown";
        }
    }

    // 获取当前路由名称
    static std::string current_route_name() {
        return route_name(select_route());
    }

    // ===== 统一BMP保存入口 =====

    // 保存BGR图像为BMP文件（统一入口）
    // @param path     输出路径
    // @param bgr_data BGR格式图像数据（连续，height*width*3字节）
    // @param width    图像宽度
    // @param height   图像高度
    // @param record   数据流记录（可选，用于CSV记录）
    static bool save_bmp(
        const std::filesystem::path& path,
        const unsigned char* bgr_data,
        int width, int height,
        data_flow_record* record = nullptr
    ) {
        auto route = select_route();
        print(MES::_log, "[图像路由] 保存BMP: route={}, path={}, size={}x{}",
              route_name(route), path.string(), width, height);

        bool result = false;
        auto start = std::chrono::high_resolution_clock::now();

        switch (route) {
            case image_save_route::YOLOV8_COMPATIBLE:
                result = save_bmp_via_yolov8(path, bgr_data, width, height);
                break;
            case image_save_route::OPENCV_DIRECT:
                result = save_bmp_via_opencv(path, bgr_data, width, height);
                break;
        }

        auto elapsed = std::chrono::duration<float, std::milli>(
            std::chrono::high_resolution_clock::now() - start).count();

        if (record) {
            record->output_path = path.string();
            record->backend_used = route_name(route);
            record->image_width = width;
            record->image_height = height;
            record->processing_time_ms = elapsed;
        }

        if (!result) {
            print(MES::_err, "[图像路由] 保存BMP失败: {}", path.string());
        } else {
            print(MES::_log, "[图像路由] 保存成功: {} ({:.1f}ms)", path.string(), elapsed);
        }

        return result;
    }

    // ===== 图像加载 =====

    // 从文件加载图像到BGR缓冲区
    // @param path    源图像路径
    // @param width   输出宽度
    // @param height  输出高度
    // @param bgr_out 输出BGR缓冲区
    static bool load_image_bgr(
        const std::filesystem::path& path,
        int& width, int& height,
        std::vector<unsigned char>& bgr_out
    ) {
#ifdef USE_OPENCV
        cv::Mat img = cv::imread(path.string(), cv::IMREAD_COLOR);
        if (img.empty()) {
            print(MES::_err, "[图像路由] 加载图像失败: {}", path.string());
            return false;
        }

        width = img.cols;
        height = img.rows;
        bgr_out.resize(static_cast<size_t>(width) * height * 3);
        std::memcpy(bgr_out.data(), img.data, bgr_out.size());
        return true;
#else
        print(MES::_err, "[图像路由] OpenCV未启用，无法加载图像: {}", path.string());
        (void)width;
        (void)height;
        (void)bgr_out;
        return false;
#endif
    }

    // 从文件加载图像，直接返回cv::Mat
    // @param path 源图像路径
    // @return cv::Mat（empty表示失败）
#ifdef USE_OPENCV
    static cv::Mat load_image_mat(const std::filesystem::path& path) {
        cv::Mat img = cv::imread(path.string(), cv::IMREAD_COLOR);
        if (img.empty()) {
            print(MES::_err, "[图像路由] 加载图像失败: {}", path.string());
        }
        return img;
    }
#endif

    // ===== 绘制工具 =====

    // 绘制矩形框
    // 使用OpenCV实现，优先利用cv::rectangle
    static void draw_rect(
        unsigned char* bgr, int img_w, int img_h,
        int x1, int y1, int x2, int y2,
        std::array<unsigned char, 3> color,
        int thickness = 2
    ) {
        // 边界裁剪
        x1 = std::max(0, std::min(x1, img_w - 1));
        x2 = std::max(0, std::min(x2, img_w - 1));
        y1 = std::max(0, std::min(y1, img_h - 1));
        y2 = std::max(0, std::min(y2, img_h - 1));
        if (x2 < x1) std::swap(x1, x2);
        if (y2 < y1) std::swap(y1, y2);

#ifdef USE_OPENCV
        // OpenCV路径：使用cv::rectangle
        cv::Mat img(img_h, img_w, CV_8UC3, bgr);
        cv::Scalar cv_color(color[0], color[1], color[2]);
        cv::rectangle(img, cv::Point(x1, y1), cv::Point(x2, y2), cv_color, thickness);
#else
        // 降级路径：逐像素绘制
        auto set_pixel = [&](int x, int y) {
            if (x < 0 || x >= img_w || y < 0 || y >= img_h) return;
            int idx = (y * img_w + x) * 3;
            bgr[idx] = color[0];
            bgr[idx+1] = color[1];
            bgr[idx+2] = color[2];
        };
        for (int t = 0; t < thickness; ++t) {
            for (int x = x1; x <= x2; ++x) {
                set_pixel(x, y1 + t);
                set_pixel(x, y2 - t);
            }
            for (int y = y1; y <= y2; ++y) {
                set_pixel(x1 + t, y);
                set_pixel(x2 - t, y);
            }
        }
#endif
    }

    // 绘制文本
    // 使用OpenCV的cv::putText，无OpenCV时降级到位图字体
    static void draw_text(
        unsigned char* bgr, int img_w, int img_h,
        int x, int y, const std::string& text,
        std::array<unsigned char, 3> color,
        int scale = 1
    ) {
#ifdef USE_OPENCV
        // OpenCV路径：使用cv::putText
        cv::Mat img(img_h, img_w, CV_8UC3, bgr);
        cv::Scalar cv_color(color[0], color[1], color[2]);
        cv::putText(img, text, cv::Point(x, y),
                    cv::FONT_HERSHEY_SIMPLEX, 0.5 * scale,
                    cv_color, 1 * scale, cv::LINE_AA);
#else
        // 降级路径：5x7位图字体
        for (size_t i = 0; i < text.size(); ++i) {
            draw_char_bitmap(bgr, img_w, img_h,
                x + static_cast<int>(i) * 6 * scale, y,
                text[i], color, scale);
        }
#endif
    }

    // ===== 损失曲线绘制 =====

    // 绘制损失曲线BMP（OpenCV专业版）
    // @param history     训练历史数据
    // @param output_path 输出路径
    // @param csv_path    CSV记录路径（可选）
    // @param model_name  模型名称（用于CSV记录）
    static void draw_loss_curve(
        const ::AI::network::api::training_history& history,
        const std::string& output_path,
        const std::string& csv_path = "",
        const std::string& model_name = ""
    ) {
        // 记录数据流
        data_flow_record record;
        record.output_path = output_path;
        record.csv_path = csv_path;
        record.backend_used = current_route_name();

        if (history.train_loss.empty()) {
            print(MES::_war, "[损失曲线] 数据为空，跳过");
            return;
        }

#ifdef USE_OPENCV
        draw_loss_curve_opencv(history, output_path);
        record.image_width = 800;
        record.image_height = 500;
#else
        print(MES::_war, "[损失曲线] OpenCV未启用，使用降级模式");
        draw_loss_curve_fallback(history, output_path);
        record.image_width = 800;
        record.image_height = 500;
#endif

        // 记录到CSV
        if (!csv_path.empty()) {
            append_csv_record(csv_path, record, model_name);
        }
    }

    // ===== CSV数据记录 =====

    // 创建数据流CSV文件头
    // 记录完整的图像处理数据流向
    static bool create_dataflow_csv(
        const std::filesystem::path& csv_path,
        const std::string& model_name = ""
    ) {
        std::ofstream csv_file(csv_path);
        if (!csv_file.is_open()) {
            print(MES::_err, "[CSV] 无法创建数据流文件: {}", csv_path.string());
            return false;
        }

        // 写入CSV头部（包含数据流说明）
        csv_file << "# 图像数据流记录 - AI网络模块\n";
        csv_file << "# 创建时间: ";
        auto now = std::chrono::system_clock::now();
        auto tt = std::chrono::system_clock::to_time_t(now);
        csv_file << std::ctime(&tt);
        csv_file << "# 模型名称: " << model_name << "\n";
        csv_file << "# 路由后端: " << current_route_name() << "\n";
        csv_file << "# 列说明:\n";
        csv_file << "#   timestamp: 记录时间戳\n";
        csv_file << "#   model_name: 模型名称\n";
        csv_file << "#   source_path: 源图像路径（图像来源）\n";
        csv_file << "#   output_path: 输出图像路径（保存位置）\n";
        csv_file << "#   backend_used: 使用的图像生成后端\n";
        csv_file << "#   width,height: 图像尺寸（像素）\n";
        csv_file << "#   num_detections: 检测目标数量\n";
        csv_file << "#   labels: 标签映射（class_id:name）\n";
        csv_file << "#   processing_time_ms: 处理耗时（毫秒）\n";
        csv_file << "timestamp,model_name,source_path,output_path,backend_used,"
                 << "width,height,num_detections,labels,processing_time_ms\n";
        csv_file.close();

        print(MES::_inf, "[CSV] 数据流文件已创建: {}", csv_path.string());
        return true;
    }

    // 追加数据流记录到CSV文件
    static void append_csv_record(
        const std::string& csv_path,
        const data_flow_record& record,
        const std::string& model_name = ""
    ) {
        std::ofstream csv_file;
        bool file_exists = std::filesystem::exists(csv_path);

        csv_file.open(csv_path, std::ios::app);
        if (!csv_file.is_open()) {
            print(MES::_err, "[CSV] 无法打开文件: {}", csv_path);
            return;
        }

        // 写入CSV头部（新文件时）
        if (!file_exists) {
            csv_file << "# 图像数据流记录\n";
            csv_file << "timestamp,model_name,source_path,output_path,backend_used,"
                     << "width,height,num_detections,labels,processing_time_ms\n";
        }

        // 时间戳
        auto now = std::chrono::system_clock::now();
        auto tt = std::chrono::system_clock::to_time_t(now);
        std::string timestamp = std::ctime(&tt);
        if (!timestamp.empty()) timestamp.pop_back();

        // 标签字符串
        std::string labels_str;
        for (const auto& [id, name] : record.labels) {
            if (!labels_str.empty()) labels_str += ";";
            labels_str += std::to_string(id) + ":" + name;
        }

        // 写入CSV行
        csv_file << timestamp << ","
                 << "\"" << model_name << "\","
                 << "\"" << record.source_path << "\","
                 << "\"" << record.output_path << "\","
                 << record.backend_used << ","
                 << record.image_width << ","
                 << record.image_height << ","
                 << record.num_detections << ","
                 << "\"" << labels_str << "\","
                 << record.processing_time_ms << "\n";

        csv_file.close();
    }

    // ===== Batch 训练集预览 =====
    // 将当前 batch 中的所有图片动态排列到固定大小窗口内显示
    // @param batch_inputs  当前 batch 的输入图像（CHW float [0,1] 格式）
    // @param batch_targets 当前 batch 的标注（cls, cx, cy, w, h 归一化）
    // @param img_size      单张图像尺寸（正方形，如 640）
    // @param window_size   预览窗口大小（如 640）
    static void draw_batch_preview(
        const std::vector<std::vector<float>>& batch_inputs,
        const std::vector<std::vector<float>>& batch_targets,
        int img_size,
        int window_size = 640
    ) {
#ifdef USE_OPENCV
        size_t count = batch_inputs.size();
        if (count == 0) return;

        // 动态计算网格：rows x cols 使所有图片紧凑排列
        int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
        int rows = static_cast<int>(std::ceil(static_cast<double>(count) / cols));

        // 每个单元格的大小
        int cell_w = window_size / cols;
        int cell_h = window_size / rows;

        // 创建画布，灰色背景
        cv::Mat canvas(window_size, window_size, CV_8UC3, cv::Scalar(114, 114, 114));

        for (size_t i = 0; i < count; ++i) {
            const auto& img = batch_inputs[i];
            if ((int)img.size() < 3 * img_size * img_size) continue;

            // 计算网格位置
            int row = static_cast<int>(i / cols);
            int col = static_cast<int>(i % cols);
            int offset_x = col * cell_w;
            int offset_y = row * cell_h;

            // CHW float [0,1] → BGR uint8，同时缩放到单元格大小
            cv::Mat single(img_size, img_size, CV_8UC3);
            for (int y = 0; y < img_size; ++y) {
                for (int x = 0; x < img_size; ++x) {
                    float r = img[0 * img_size * img_size + y * img_size + x];
                    float g = img[1 * img_size * img_size + y * img_size + x];
                    float b = img[2 * img_size * img_size + y * img_size + x];
                    single.at<cv::Vec3b>(y, x) = cv::Vec3b(
                        static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f)),
                        static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f)),
                        static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f))
                    );
                }
            }

            // 绘制标注框（target: cls, cx, cy, w, h 归一化 [0,1]）
            if (i < batch_targets.size() && !batch_targets[i].empty()) {
                const auto& tgt = batch_targets[i];
                int cls_id = static_cast<int>(tgt[0]);
                float cx = tgt[1] * img_size, cy = tgt[2] * img_size;
                float bw = tgt[3] * img_size, bh = tgt[4] * img_size;
                int x1 = std::max(0, static_cast<int>(cx - bw / 2));
                int y1 = std::max(0, static_cast<int>(cy - bh / 2));
                int x2 = std::min(img_size - 1, static_cast<int>(cx + bw / 2));
                int y2 = std::min(img_size - 1, static_cast<int>(cy + bh / 2));
                cv::rectangle(single, cv::Point(x1, y1), cv::Point(x2, y2),
                              cv::Scalar(0, 255, 0), 2);
                cv::putText(single, "cls=" + std::to_string(cls_id),
                            cv::Point(x1, std::max(0, y1 - 5)),
                            cv::FONT_HERSHEY_SIMPLEX, 0.6,
                            cv::Scalar(0, 255, 0), 2);
            }

            // 缩放到单元格大小并放置到画布
            cv::Mat resized;
            cv::resize(single, resized, cv::Size(cell_w, cell_h));
            // 边界裁剪，防止溢出
            int paste_w = std::min(cell_w, window_size - offset_x);
            int paste_h = std::min(cell_h, window_size - offset_y);
            resized(cv::Rect(0, 0, paste_w, paste_h))
                .copyTo(canvas(cv::Rect(offset_x, offset_y, paste_w, paste_h)));
        }

        cv::imshow("Dataset Preview - batch", canvas);
        cv::waitKey(1);
#endif
    }

private:
    // ===== YOLOv8兼容层路径：保存BMP =====
    static bool save_bmp_via_yolov8(
        const std::filesystem::path& path,
        const unsigned char* bgr_data,
        int width, int height
    ) {
#ifdef USE_OPENCV
        // 创建OpenCV Mat并保存
        cv::Mat img(height, width, CV_8UC3, const_cast<unsigned char*>(bgr_data));
        return cv::imwrite(path.string(), img);
#else
        return save_bmp_fallback(path, bgr_data, width, height);
#endif
    }

    // ===== OpenCV直接路径：保存BMP =====
    static bool save_bmp_via_opencv(
        const std::filesystem::path& path,
        const unsigned char* bgr_data,
        int width, int height
    ) {
#ifdef USE_OPENCV
        cv::Mat img(height, width, CV_8UC3, const_cast<unsigned char*>(bgr_data));
        return cv::imwrite(path.string(), img);
#else
        return save_bmp_fallback(path, bgr_data, width, height);
#endif
    }

    // ===== 简易BMP写入（无OpenCV降级路径） =====
    static bool save_bmp_fallback(
        const std::filesystem::path& path,
        const unsigned char* rgb_data,
        int width, int height
    ) {
        int row_size = ((width * 3 + 3) / 4) * 4;
        int pixel_data_size = row_size * height;
        int file_size = 14 + 40 + pixel_data_size;

        std::ofstream ofs(path, std::ios::binary);
        if (!ofs.is_open()) return false;

        // BMP文件头（14字节）
        unsigned char file_header[14] = {0};
        file_header[0] = 'B'; file_header[1] = 'M';
        std::memcpy(file_header + 2, &file_size, 4);
        file_header[10] = 54;
        ofs.write(reinterpret_cast<const char*>(file_header), 14);

        // DIB头（40字节）
        unsigned char dib_header[40] = {0};
        int header_size = 40;
        std::memcpy(dib_header + 0, &header_size, 4);
        std::memcpy(dib_header + 4, &width, 4);
        std::memcpy(dib_header + 8, &height, 4);
        short planes = 1, bpp = 24;
        std::memcpy(dib_header + 12, &planes, 2);
        std::memcpy(dib_header + 14, &bpp, 2);
        std::memcpy(dib_header + 20, &pixel_data_size, 4);
        ofs.write(reinterpret_cast<const char*>(dib_header), 40);

        // 像素数据（BMP底部行优先，BGR格式）
        std::vector<unsigned char> row(row_size, 0);
        for (int y = height - 1; y >= 0; --y) {
            for (int x = 0; x < width; ++x) {
                int src_idx = (y * width + x) * 3;
                row[x * 3 + 0] = rgb_data[src_idx + 2]; // B
                row[x * 3 + 1] = rgb_data[src_idx + 1]; // G
                row[x * 3 + 2] = rgb_data[src_idx + 0]; // R
            }
            ofs.write(reinterpret_cast<const char*>(row.data()), row_size);
        }
        return true;
    }

    // ===== OpenCV损失曲线绘制 =====
#ifdef USE_OPENCV
    static void draw_loss_curve_opencv(
        const ::AI::network::api::training_history& history,
        const std::string& output_path
    ) {
        const int img_w = 800, img_h = 500;
        const int margin_l = 60, margin_r = 30, margin_t = 50, margin_b = 50;
        const int plot_w = img_w - margin_l - margin_r;
        const int plot_h = img_h - margin_t - margin_b;

        // 白色背景
        cv::Mat canvas(img_h, img_w, CV_8UC3, cv::Scalar(245, 245, 245));

        // 坐标轴
        cv::line(canvas, cv::Point(margin_l, margin_t),
                 cv::Point(margin_l, margin_t + plot_h), cv::Scalar(50, 50, 50), 1);
        cv::line(canvas, cv::Point(margin_l, margin_t + plot_h),
                 cv::Point(margin_l + plot_w, margin_t + plot_h), cv::Scalar(50, 50, 50), 1);

        // 网格线
        for (int i = 0; i <= 5; ++i) {
            int y = margin_t + plot_h * i / 5;
            cv::line(canvas, cv::Point(margin_l, y),
                     cv::Point(margin_l + plot_w, y), cv::Scalar(200, 200, 200), 1);
        }

        // 数据范围
        float max_loss = *std::max_element(history.train_loss.begin(), history.train_loss.end());
        float min_loss = *std::min_element(history.train_loss.begin(), history.train_loss.end());
        if (max_loss == min_loss) max_loss = min_loss + 1.0f;
        int n = static_cast<int>(history.train_loss.size());

        // 标题
        cv::putText(canvas, "Training Loss Curve",
                    cv::Point(img_w / 2 - 100, 30),
                    cv::FONT_HERSHEY_SIMPLEX, 0.7, cv::Scalar(50, 50, 50), 2);

        // 图例
        cv::rectangle(canvas, cv::Point(margin_l + 10, margin_t + 15),
                      cv::Point(margin_l + 30, margin_t + 25), cv::Scalar(60, 80, 220), -1);
        cv::putText(canvas, "Train Loss",
                    cv::Point(margin_l + 35, margin_t + 25),
                    cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar(50, 50, 50), 1);

        // 绘制训练损失曲线
        std::vector<cv::Point> train_pts;
        for (int i = 0; i < n; ++i) {
            int x = margin_l + (n == 1 ? plot_w / 2 : plot_w * i / (n - 1));
            int y = margin_t + plot_h -
                    static_cast<int>(plot_h * (history.train_loss[i] - min_loss) / (max_loss - min_loss));
            train_pts.push_back(cv::Point(x, y));
            cv::circle(canvas, cv::Point(x, y), 3, cv::Scalar(60, 80, 220), -1);
        }
        if (train_pts.size() >= 2) {
            for (size_t i = 0; i + 1 < train_pts.size(); ++i) {
                cv::line(canvas, train_pts[i], train_pts[i + 1],
                         cv::Scalar(60, 80, 220), 2, cv::LINE_AA);
            }
        }

        // 绘制验证损失曲线（如果有）
        if (!history.val_loss.empty() && history.val_loss.size() == static_cast<size_t>(n)) {
            cv::rectangle(canvas, cv::Point(margin_l + 140, margin_t + 15),
                          cv::Point(margin_l + 160, margin_t + 25), cv::Scalar(60, 200, 60), -1);
            cv::putText(canvas, "Val Loss",
                        cv::Point(margin_l + 165, margin_t + 25),
                        cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar(50, 50, 50), 1);

            std::vector<cv::Point> val_pts;
            for (int i = 0; i < n; ++i) {
                int x = margin_l + (n == 1 ? plot_w / 2 : plot_w * i / (n - 1));
                int y = margin_t + plot_h -
                        static_cast<int>(plot_h * (history.val_loss[i] - min_loss) / (max_loss - min_loss));
                val_pts.push_back(cv::Point(x, y));
                cv::circle(canvas, cv::Point(x, y), 3, cv::Scalar(60, 200, 60), -1);
            }
            if (val_pts.size() >= 2) {
                for (size_t i = 0; i + 1 < val_pts.size(); ++i) {
                    cv::line(canvas, val_pts[i], val_pts[i + 1],
                             cv::Scalar(60, 200, 60), 2, cv::LINE_AA);
                }
            }
        }

        // 保存
        cv::imwrite(output_path, canvas);
        print(MES::_inf, "[损失曲线] 已保存: {}", output_path);
    }
#endif

    // ===== 损失曲线简易绘制（无OpenCV降级） =====
    static void draw_loss_curve_fallback(
        const ::AI::network::api::training_history& history,
        const std::string& output_path
    ) {
        const int img_w = 800, img_h = 500;
        const int margin_l = 60, margin_r = 30, margin_t = 50, margin_b = 50;
        const int plot_w = img_w - margin_l - margin_r;
        const int plot_h = img_h - margin_t - margin_b;

        std::vector<unsigned char> rgb(img_w * img_h * 3, 245);

        auto set_px = [&](int x, int y, unsigned char r, unsigned char g, unsigned char b) {
            if (x < 0 || x >= img_w || y < 0 || y >= img_h) return;
            int idx = (y * img_w + x) * 3;
            rgb[idx] = r; rgb[idx+1] = g; rgb[idx+2] = b;
        };

        // 坐标轴
        for (int x = margin_l; x <= margin_l + plot_w; ++x) {
            set_px(x, margin_t, 50, 50, 50);
            set_px(x, margin_t + plot_h, 50, 50, 50);
        }
        for (int y = margin_t; y <= margin_t + plot_h; ++y) {
            set_px(margin_l, y, 50, 50, 50);
            set_px(margin_l + plot_w, y, 50, 50, 50);
        }

        float max_loss = *std::max_element(history.train_loss.begin(), history.train_loss.end());
        float min_loss = *std::min_element(history.train_loss.begin(), history.train_loss.end());
        if (max_loss == min_loss) max_loss = min_loss + 1.0f;
        int n = static_cast<int>(history.train_loss.size());

        // 网格线
        for (int i = 0; i <= 5; ++i) {
            int y = margin_t + plot_h * i / 5;
            for (int x = margin_l; x <= margin_l + plot_w; x += 4)
                set_px(x, y, 200, 200, 200);
        }

        // 损失曲线
        for (int i = 0; i < n; ++i) {
            int x = margin_l + (n == 1 ? plot_w / 2 : plot_w * i / (n - 1));
            int y = margin_t + plot_h -
                    static_cast<int>(plot_h * (history.train_loss[i] - min_loss) / (max_loss - min_loss));

            for (int dx = -2; dx <= 2; ++dx)
                for (int dy = -2; dy <= 2; ++dy)
                    set_px(x + dx, y + dy, 220, 80, 60);

            if (i + 1 < n) {
                int x2 = margin_l + plot_w * (i + 1) / (n - 1);
                int y2 = margin_t + plot_h -
                         static_cast<int>(plot_h * (history.train_loss[i+1] - min_loss) / (max_loss - min_loss));

                int bres_dx = std::abs(x2 - x), bres_dy = std::abs(y2 - y);
                int sx = x < x2 ? 1 : -1, sy = y < y2 ? 1 : -1;
                int err = bres_dx - bres_dy, cx = x, cy = y;
                while (true) {
                    for (int t = -1; t <= 1; ++t) {
                        set_px(cx + t, cy, 60, 80, 220);
                        set_px(cx, cy + t, 60, 80, 220);
                    }
                    if (cx == x2 && cy == y2) break;
                    int e2 = 2 * err;
                    if (e2 > -bres_dy) { err -= bres_dy; cx += sx; }
                    if (e2 < bres_dx) { err += bres_dx; cy += sy; }
                }
            }
        }

        save_bmp_fallback(output_path, rgb.data(), img_w, img_h);
    }

    // ===== 5x7位图字体绘制 =====
    static void draw_char_bitmap(
        unsigned char* rgb, int img_w, int img_h,
        int cx, int cy, char ch,
        std::array<unsigned char, 3> color, int scale = 1
    ) {
        // 5x7位图字体数据（ASCII 32-95）
        static const unsigned char font5x7[][7] = {
            {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // 32 ' '
            {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, // 33 '!'
            {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00}, // 34 '"'
            {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, // 35 '#'
            {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, // 36 '$'
            {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, // 37 '%'
            {0x08,0x14,0x14,0x08,0x15,0x12,0x0D}, // 38 '&'
            {0x04,0x04,0x08,0x00,0x00,0x00,0x00}, // 39 '''
            {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, // 40 '('
            {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, // 41 ')'
            {0x00,0x04,0x15,0x0E,0x15,0x04,0x00}, // 42 '*'
            {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, // 43 '+'
            {0x00,0x00,0x00,0x00,0x00,0x04,0x08}, // 44 ','
            {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, // 45 '-'
            {0x00,0x00,0x00,0x00,0x00,0x00,0x04}, // 46 '.'
            {0x00,0x01,0x02,0x04,0x08,0x10,0x00}, // 47 '/'
            {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // 48 '0'
            {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 49 '1'
            {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, // 50 '2'
            {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, // 51 '3'
            {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // 52 '4'
            {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 53 '5'
            {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // 54 '6'
            {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 55 '7'
            {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // 56 '8'
            {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 57 '9'
            {0x00,0x00,0x04,0x00,0x00,0x04,0x00}, // 58 ':'
            {0x00,0x00,0x04,0x00,0x00,0x04,0x08}, // 59 ';'
            {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, // 60 '<'
            {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, // 61 '='
            {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, // 62 '>'
            {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, // 63 '?'
            {0x0E,0x11,0x1D,0x15,0x1D,0x10,0x0E}, // 64 '@'
            {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, // 65 'A'
            {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // 66 'B'
            {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, // 67 'C'
            {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, // 68 'D'
            {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, // 69 'E'
            {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // 70 'F'
            {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, // 71 'G'
            {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // 72 'H'
            {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, // 73 'I'
            {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // 74 'J'
            {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // 75 'K'
            {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // 76 'L'
            {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, // 77 'M'
            {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, // 78 'N'
            {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, // 79 'O'
            {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // 80 'P'
            {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, // 81 'Q'
            {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // 82 'R'
            {0x0E,0x11,0x10,0x0E,0x01,0x11,0x0E}, // 83 'S'
            {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // 84 'T'
            {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, // 85 'U'
            {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // 86 'V'
            {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, // 87 'W'
            {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // 88 'X'
            {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, // 89 'Y'
            {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // 90 'Z'
            {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, // 91 '['
            {0x00,0x10,0x08,0x04,0x02,0x01,0x00}, // 92 '\'
            {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, // 93 ']'
            {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, // 94 '^'
            {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, // 95 '_'
        };

        if (ch < 32 || ch > 95 || ch >= 127) return;
        int idx = ch - 32;
        const auto& glyph = font5x7[idx];

        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (glyph[row] & (1 << (4 - col))) {
                    for (int sy = 0; sy < scale; ++sy) {
                        for (int sx = 0; sx < scale; ++sx) {
                            int px = cx + col * scale + sx;
                            int py = cy + row * scale + sy;
                            if (px >= 0 && px < img_w && py >= 0 && py < img_h) {
                                int off = (py * img_w + px) * 3;
                                rgb[off] = color[0];
                                rgb[off+1] = color[1];
                                rgb[off+2] = color[2];
                            }
                        }
                    }
                }
            }
        }
    }
};

} // namespace core
} // namespace network
} // namespace AI