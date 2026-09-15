/**
 * @file screen_capture.h
 * @brief 屏幕捕获模块声明
 *
 * 使用 DXGI Desktop Duplication API 实现高性能屏幕捕获。
 * 声明与实现分离，D3D11/COM 资源通过 RAII ComPtr 自动管理。
 * 仅在 Windows 平台下可用。
 */

#pragma once

#include <thread>
#include <mutex>
#include <vector>
#include <memory>
#include <string>
#include <opencv2/core.hpp>

#ifdef _WIN32
#include "com_ptr.h"
#endif

namespace CV::capture {

// 显示器信息（纯数据，不含 DXGI 接口指针）
struct MonitorInfo {
    int index = 0;
    std::string device_name;
    int x = 0, y = 0;
    int width = 0, height = 0;
    bool is_primary = false;
};

// 屏幕捕获类
class ScreenCapture {
public:
    ScreenCapture() = default;
    ScreenCapture(int monitor_index, int fps, bool show);
    ~ScreenCapture();

    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    // 初始化屏幕捕获
    void init(int monitor_index = 0, int fps = 30, bool show = false);

    // 启动/停止屏幕捕获
    bool start();
    void stop();

    // 状态查询
    bool is_run();
    bool is_show();
    void set_show(bool show = false);

    // 获取最新的屏幕截图
    cv::Mat get_image();

    // 获取显示器信息
    std::vector<MonitorInfo> get_monitors();

    // 切换显示器
    bool switch_monitor(int monitor_index);

private:
    // 内部方法
    bool init_d3d11();
    bool enumerate_monitors();
    bool select_monitor(int monitor_index);
    bool init_desktop_duplication();
    void capture_thread_func();
    bool capture_frame();
    void cleanup();

    static std::string convert_wstring_to_string(const std::wstring& wstr);

    // 状态
    int m_monitor_index = 0;
    bool m_is_init = false;
    int64_t m_fps_time = 0;

    std::thread m_capture_thread;

    std::mutex m_mtx_run;
    bool m_running = false;

    bool m_is_show = false;
    std::mutex m_mtx_show;

    cv::Mat m_image;
    std::mutex m_mtx_image;

    // 显示器数据（含 DXGI 裸指针，生命周期由本类管理）
    std::mutex m_mtx_monitors;

    struct MonitorData {
        MonitorInfo info;
#ifdef _WIN32
        IDXGIOutput* output = nullptr;
        IDXGIOutputDuplication* duplication = nullptr;
#endif
    };

    std::vector<std::unique_ptr<MonitorData>> m_monitors;
    MonitorData* m_selected_monitor = nullptr;

    // D3D11 / DXGI 资源（RAII 自动释放）
#ifdef _WIN32
    ComPtr<ID3D11Device>        m_d3d_device;
    ComPtr<ID3D11DeviceContext> m_d3d_context;
    ComPtr<IDXGIDevice>         m_dxgi_device;
    ComPtr<IDXGIAdapter>        m_dxgi_adapter;
#endif
};

} // namespace CV::capture
