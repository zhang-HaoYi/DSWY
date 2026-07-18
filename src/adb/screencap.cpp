/**
 * @file screencap.cpp
 * @brief ADB 屏幕截图功能实现
 */

#include "adb/screencap.hpp"

#ifdef MYLIB_ADB_WITH_OPENCV

#include "message/print.hpp"
#include <chrono>

namespace adb {

ScreenCap::ScreenCap(const std::string& adb_path, int timeout)
    : AdbDevice(adb_path)
    , timeout_(timeout) {
    print(MES::_inf, "<ADB_ScreenCap> 初始化");
}

ScreenCap::~ScreenCap() {
    {
        std::lock_guard<std::mutex> lock(mtx_run_);
        if (!running_) {
            print(MES::_war, "<ADB_ScreenCap> 未启动，无需释放资源");
            return;
        }
        running_ = false;
    }
    if (capture_thread_.joinable()) {
        capture_thread_.join();
    }

    adb_pipe_.stop();
    print(MES::_inf, "<ADB_ScreenCap> 释放资源");
}

void ScreenCap::start() {
    if (fps_ == 0) {
        print(MES::_err, "<ADB_ScreenCap> 请设置帧率");
        return;
    }

    if (get_device() == "") {
        print(MES::_err, "<ADB_ScreenCap> 请指定设备名称");
        return;
    }

    std::string cmd = "while true; do screencap; done";
    adb_pipe_.init(get_adb_path(), { "-s", get_device(), "exec-out", cmd });

    if (!adb_pipe_.start()) {
        print(MES::_err, "<ADB_ScreenCap> 启动ADB进程失败");
        return;
    }

    running_ = true;
    capture_thread_ = std::thread(&ScreenCap::capture, this);

    print(MES::_inf, "<ADB_ScreenCap> 开始截图");
}

void ScreenCap::set_fps(int fps_value) {
    fps_ = fps_value;
    print(MES::_inf, "<ADB_ScreenCap> 设置帧率为：" + std::to_string(fps_));
}

void ScreenCap::get_screen_img(cv::Mat& img) {
    std::lock_guard<std::mutex> lock(mtx_img_);
    if (!screen_img_.empty()) {
        img = screen_img_.clone();
    }
}

void ScreenCap::capture() {
    print(MES::_inf, "<ADB_ScreenCap> 开始截图线程");
    const float fps_time = 1.0f / fps_;
    std::string output;

    last_frame_time_ = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();

    while (true) {
        auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()
        ).count();

        if (!adb_pipe_.isProcessAlive()) {
            print(MES::_err, "<ADB_ScreenCap> ADB 子进程已退出，尝试重启...");
            restart();
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            continue;
        }

        if (now - last_frame_time_ > max_frame_gap_ms_) {
            print(MES::_war, "<ADB_ScreenCap> 超过 " + std::to_string(max_frame_gap_ms_ / 1000) + " 秒无新帧，重启投屏...");
            restart();
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            continue;
        }

        {
            std::lock_guard<std::mutex> lock(mtx_run_);
            if (!running_) break;
        }

        output = adb_pipe_.readOutput(timeout_);
        if (output.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        frame_buffer_.insert(frame_buffer_.end(), output.begin(), output.end());
        
        frame_processed_ = false;
        const size_t max_search = 65536;

        while (frame_buffer_.size() >= 12) {
            if (is_valid_header(frame_buffer_.data(), frame_buffer_.size())) {
                uint32_t frame_w = *reinterpret_cast<uint32_t*>(frame_buffer_.data());
                uint32_t frame_h = *reinterpret_cast<uint32_t*>(frame_buffer_.data() + 4);
                size_t pixel_size = (size_t)frame_w * frame_h * 4;
                size_t total_frame_size = 12 + pixel_size;

                if (frame_buffer_.size() >= total_frame_size) {
                    std::string pixels(frame_buffer_.begin() + 12, frame_buffer_.begin() + total_frame_size);
                    {
                        std::lock_guard<std::mutex> lock(mtx_img_);
                        this->w_ = frame_w;
                        this->h_ = frame_h;
                        cv::Mat rgba(frame_h, frame_w, CV_8UC4, (void*)pixels.data());
                        cv::cvtColor(rgba, screen_img_, cv::COLOR_RGBA2BGR);
                    }
                    last_frame_time_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()
                    ).count();
                    frame_buffer_.erase(frame_buffer_.begin(), frame_buffer_.begin() + total_frame_size);
                    frame_processed_ = true;
                }
                else {
                    break;
                }
            }
            else {
                bool found_sync = false;
                size_t search_limit = std::min(frame_buffer_.size(), max_search);
                for (size_t i = 1; i < search_limit; ++i) {
                    if (is_valid_header(frame_buffer_.data() + i, frame_buffer_.size() - i)) {
                        print(MES::_inf, "<ADB_ScreenCap> 帧同步恢复，跳过 " + std::to_string(i) + " 字节");
                        frame_buffer_.erase(frame_buffer_.begin(), frame_buffer_.begin() + i);
                        found_sync = true;
                        break;
                    }
                }
                if (!found_sync) {
                    print(MES::_err, "<ADB_ScreenCap> 无法同步帧，清空缓冲区");
                    frame_buffer_.clear();
                    break;
                }
            }
        }

        if (frame_processed_) {
            std::this_thread::sleep_for(std::chrono::milliseconds((int)(fps_time * 1000)));
        }
    }
    print(MES::_inf, "<ADB_ScreenCap> 截图线程结束");
}

bool ScreenCap::is_valid_header(const char* data, size_t len) {
    if (len < 12) return false;
    uint32_t header_w = *reinterpret_cast<const uint32_t*>(data);
    uint32_t header_h = *reinterpret_cast<const uint32_t*>(data + 4);
    return (header_w > 0 && header_w <= 10000 && header_h > 0 && header_h <= 10000);
}

void ScreenCap::restart() {
    print(MES::_inf, "<ADB_ScreenCap> 开始重启...");

    adb_pipe_.stop();

    {
        std::lock_guard<std::mutex> lock(mtx_img_);
        screen_img_.release();
    }
    frame_buffer_.clear();

    std::string cmd = "while true; do screencap; done";
    adb_pipe_.init(get_adb_path(), { "-s", get_device(), "exec-out", cmd });
    if (!adb_pipe_.start()) {
        print(MES::_err, "<ADB_ScreenCap> 重启失败：ADB 启动失败");
        std::lock_guard<std::mutex> lock(mtx_run_);
        running_ = false;
        return;
    }

    last_frame_time_ = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();

    print(MES::_inf, "<ADB_ScreenCap> 重启完成");
}

} // namespace adb

#endif // MYLIB_ADB_WITH_OPENCV
