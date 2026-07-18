#pragma once
// RealSense 深度相机实现，基于 Intel RealSense SDK
#include "camera_base.h"
#ifdef REALSENSE2_FOUND
#include <librealsense2/rs.hpp>
#endif
#include <memory>

namespace CV {

    /**
     * @class RealSense_Camera
     * @brief RealSense 深度相机实现，基于 Intel RealSense SDK
     * 
     * 该类继承自 camera_base，实现了基于 Intel RealSense SDK 的深度相机操作，
     * 支持获取彩色图像和深度图像，以及深度图像与彩色图像的对齐。
     */
    class RealSense_Camera : public camera_base {
    public:
        /**
         * @brief 构造函数
         */
        RealSense_Camera() = default;

        /**
         * @brief 析构函数，停止采集并释放资源
         */
        ~RealSense_Camera() override { stop(); }

        /**
         * @brief 初始化 RealSense 相机
         * @param device_id 设备ID
         * @param fps 帧率，默认为30
         * @param show 是否显示预览窗口，默认为false
         * @return 初始化是否成功
         * 
         * 初始化 RealSense 相机，配置彩色流和深度流，设置帧率和预览窗口。
         */
        bool init(int device_id, int fps = 30, bool show = false) override {
            // 检查是否已经初始化
            if (is_initialized_) {
                print(MES::_err, "<RealSense_Camera> 已经初始化");
                return false;
            }

            // 检查是否有 RealSense 设备连接
            rs2::context tmp_ctx;
            auto devices = tmp_ctx.query_devices();
            if (devices.size() == 0) {
                print(MES::_err, "<RealSense_Camera> 未检测到任何 RealSense 设备，请检查连接和驱动");
                return false;
            }
            print(MES::_inf, "<RealSense_Camera> 检测到 "+std::to_string(devices.size())+" 个设备");

            // 设置设备ID和参数
            device_id_ = device_id;
            frame_interval_ = std::chrono::milliseconds(1000 / fps);
            show_flag_ = show;
            window_name_ = "RealSense Camera " + std::to_string(device_id);

            // 配置 RealSense 流参数
            rs2::config config;

            // 根据设备ID选择特定设备
            try {
                auto ctx_devices = ctx_.query_devices();
                if (device_id >= 0 && device_id < static_cast<int>(ctx_devices.size())) {
                    std::string serial = ctx_devices[device_id].get_info(RS2_CAMERA_INFO_SERIAL_NUMBER);
                    config.enable_device(serial);
                    print(MES::_inf, "<RealSense_Camera> 启用设备序列号: "+serial);
                } else if (device_id >= 0) {
                    print(MES::_war, "<RealSense_Camera> 设备ID无效，将使用默认设备");
                }
            } catch (const rs2::error& e) {
                print(MES::_war, "<RealSense_Camera> 查询设备失败: ", e.what());
                return false;
            }

            // 启用彩色流和深度流（分辨率可根据需要调整）
            config.enable_stream(RS2_STREAM_COLOR, 1280, 720, RS2_FORMAT_BGR8, fps);
            config.enable_stream(RS2_STREAM_DEPTH, 1280, 720, RS2_FORMAT_Z16, fps);

            // 启用深度与彩色对齐
            enable_align_ = true;

            try {
                // 启动相机管道
                pipeline_profile_ = pipeline_.start(config);
                
                // 获取深度缩放因子（毫米转米）
                auto depth_sensor = pipeline_profile_.get_device().first<rs2::depth_sensor>();
                if (depth_sensor) {
                    depth_scale_ = depth_sensor.get_depth_scale();
                    print(MES::_inf, "<RealSense_Camera> 深度缩放因子: ", depth_scale_);
                } else {
                    print(MES::_war, "<RealSense_Camera> 未找到深度传感器，使用默认缩放因子");
                }

                // 预先创建对齐对象
                align_ = std::make_unique<rs2::align>(RS2_STREAM_COLOR);
                
                // 标记为已初始化
                is_initialized_ = true;
                print(MES::_inf, "<RealSense_Camera> 初始化成功");
                return true;
            } catch (const rs2::error& e) {
                print(MES::_err, "<RealSense_Camera> RealSense错误: ", e.what());
                return false;
            } catch (const std::exception& e) {
                print(MES::_err, "<RealSense_Camera> 异常: ", e.what());
                return false;
            } catch (...) {
                print(MES::_err, "<RealSense_Camera> 未知错误");
                return false;
            }
        }

        /**
         * @brief 获取深度图像
         * @param output 输出深度图像
         * @return 获取是否成功
         * 
         * 重写基类方法，返回深度图像。
         */
        bool get_depth_image(cv::Mat& output) override {
            std::lock_guard<std::mutex> lock(depth_mutex_);
            if (depth_image_.empty()) return false;
            output = depth_image_;
            return true;
        }

        /**
         * @brief 获取对齐后的深度图像（深度对齐到彩色）
         * @param output 输出对齐后的深度图像
         * @return 获取是否成功
         * 
         * 返回与彩色图像对齐的深度图像，便于后续处理。
         */
        bool get_aligned_depth_image(cv::Mat& output) {
            std::lock_guard<std::mutex> lock(aligned_depth_mutex_);
            if (aligned_depth_image_.empty()) return false;
            output = aligned_depth_image_;
            return true;
        }

        /**
         * @brief 获取深度图像并转换为米单位
         * @param output 输出深度图像（米单位，float类型）
         * @return 获取是否成功
         * 
         * 将深度图像从毫米单位转换为米单位，方便后续处理。
         */
        bool get_depth_in_meters(cv::Mat& output) {
            std::lock_guard<std::mutex> lock(depth_mutex_);
            if (depth_image_.empty()) return false;
            // 16UC1 -> 32FC1，乘以缩放因子得到米
            depth_image_.convertTo(output, CV_32F, depth_scale_);
            return true;
        }

        // 获取深度参数
        float get_depth_scale() const { return depth_scale_; }

        /**
         * @brief 获取相机内参
         * @param color_intrinsics 输出彩色相机内参
         * @param depth_intrinsics 输出深度相机内参
         * @return 获取是否成功
         * 
         * 获取彩色相机和深度相机的内参，用于后续的3D重建等操作。
         */
        bool get_intrinsics(rs2_intrinsics& color_intrinsics, rs2_intrinsics& depth_intrinsics) {
            if (!is_initialized_) return false;

            try {
                auto color_stream = pipeline_profile_.get_stream(RS2_STREAM_COLOR);
                auto depth_stream = pipeline_profile_.get_stream(RS2_STREAM_DEPTH);
                color_intrinsics = color_stream.as<rs2::video_stream_profile>().get_intrinsics();
                depth_intrinsics = depth_stream.as<rs2::video_stream_profile>().get_intrinsics();
                return true;
            } catch (const rs2::error& e) {
                print(MES::_err, "<RealSense_Camera> 获取内参失败: ", e.what());
                return false;
            }
        }

        /**
         * @brief 设置是否启用深度与彩色对齐
         * @param enable 是否启用对齐
         * 
         * 启用或禁用深度图像与彩色图像的对齐功能。
         */
        void set_align_enabled(bool enable) {
            enable_align_ = enable;
        }

    protected:
        /**
         * @brief 采集一帧图像
         * @param color 输出彩色图像
         * @param depth 输出深度图像
         * @return 采集是否成功
         * 
         * 从 RealSense 相机采集一帧彩色图像和深度图像，支持深度与彩色对齐。
         */
        bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override {
            if (!is_initialized_) return false;

            try {
                // 等待一帧数据
                rs2::frameset frameset = pipeline_.wait_for_frames();

                if (enable_align_ && align_) {
                    // 使用预创建的对齐对象进行深度与彩色对齐
                    rs2::frameset aligned_frames = align_->process(frameset);
                    rs2::video_frame color_frame = aligned_frames.get_color_frame();
                    rs2::depth_frame aligned_depth_frame = aligned_frames.get_depth_frame();

                    if (!color_frame || !aligned_depth_frame) {
                        print(MES::_err, "<RealSense_Camera> 对齐后获取帧失败");
                        return false;
                    }

                    // 转换为 OpenCV Mat
                    frame_to_mat(color_frame, color);
                    frame_to_mat(aligned_depth_frame, depth);

                    // 缓存对齐后的深度图
                    cv::Mat aligned_depth;
                    frame_to_mat(aligned_depth_frame, aligned_depth);
                    {
                        std::lock_guard<std::mutex> lock(aligned_depth_mutex_);
                        std::swap(aligned_depth_image_, aligned_depth);
                    }
                } else {
                    // 不对齐，直接获取彩色和深度帧
                    rs2::video_frame color_frame = frameset.get_color_frame();
                    rs2::depth_frame depth_frame = frameset.get_depth_frame();

                    if (!color_frame || !depth_frame) {
                        print(MES::_err, "<RealSense_Camera> 获取帧失败");
                        return false;
                    }

                    // 转换为 OpenCV Mat
                    frame_to_mat(color_frame, color);
                    frame_to_mat(depth_frame, depth);
                }

                return !color.empty() && !depth.empty();

            } catch (const rs2::error& e) {
                print(MES::_err, "<RealSense_Camera> 采集错误: ", e.what());
                return false;
            } catch (const std::exception& e) {
                print(MES::_err, "<RealSense_Camera> 采集异常: ", e.what());
                return false;
            } catch (...) {
                print(MES::_err, "<RealSense_Camera> 未知采集错误");
                return false;
            }
        }

    private:
        rs2::context ctx_; ///< RealSense 上下文
        rs2::pipeline pipeline_; ///< RealSense 管道
        rs2::pipeline_profile pipeline_profile_; ///< 管道配置文件
        std::unique_ptr<rs2::align> align_; ///< 对齐对象

        float depth_scale_ = 0.001f; ///< 深度缩放因子（毫米转米）
        int device_id_ = 0; ///< 设备ID
        bool enable_align_ = true; ///< 是否启用深度与彩色对齐

        cv::Mat aligned_depth_image_; ///< 对齐后的深度图像缓存
        std::mutex aligned_depth_mutex_; ///< 对齐后的深度图像缓存的互斥锁

        /**
         * @brief 将 RealSense 帧转换为 OpenCV Mat
         * @param f RealSense 帧
         * @param output 输出 OpenCV Mat
         * 
         * 直接写入目标 Mat，避免额外拷贝，提高性能。
         */
        static void frame_to_mat(const rs2::frame& f, cv::Mat& output) {
            if (!f) {
                output = cv::Mat();
                return;
            }

            rs2::video_frame vf = f.as<rs2::video_frame>();
            const int width = vf.get_width();
            const int height = vf.get_height();

            if (f.is<rs2::depth_frame>()) {
                // 深度帧：16位无符号整数（毫米单位）
                output.create(height, width, CV_16UC1);
                memcpy(output.data, vf.get_data(), width * height * sizeof(uint16_t));
            } else {
                // 彩色帧处理
                auto format = f.get_profile().format();
                if (format == RS2_FORMAT_BGR8) {
                    output.create(height, width, CV_8UC3);
                    memcpy(output.data, vf.get_data(), width * height * 3);
                } else if (format == RS2_FORMAT_RGB8) {
                    cv::Mat rgb(height, width, CV_8UC3, const_cast<void*>(vf.get_data()));
                    cv::cvtColor(rgb, output, cv::COLOR_RGB2BGR);
                } else {
                    // 其他格式（如YUYV）尝试转换，若失败返回空
                    print(MES::_war, "<RealSense_Camera> 不支持的帧格式: ", format);
                    output = cv::Mat();
                }
            }
        }
    };

} // namespace CV