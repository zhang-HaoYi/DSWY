/**
 * @file screen_capture_decl.h
 * @brief 屏幕捕获声明
 * 
 * 仅包含类和函数声明，不包含实现
 * 用于编译库模式
 */

#pragma once

#include <thread>
#include <mutex>
#include <vector>
#include <memory>
#include <opencv2/opencv.hpp>

// Windows Desktop Duplication API
#ifdef _WIN32
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3d11_1.h>
#endif

namespace CV {

// 显示器信息结构体
struct monitor_info {
    int index;                          // 显示器索引
    std::string device_name;            // 设备名称
    int x, y;                           // 显示器位置
    int width, height;                  // 显示器分辨率
    bool is_primary;                    // 是否为主显示器
#ifdef _WIN32
    IDXGIOutput* output = nullptr;                // DXGI 输出接口
    IDXGIOutputDuplication* duplication = nullptr; // Desktop Duplication 接口
#endif
};

// 屏幕捕获类声明
class screen_capture {
public:
    screen_capture() = default;
    screen_capture(int monitor_index, int FPS, bool show);
    ~screen_capture();

    // 禁止拷贝
    screen_capture(const screen_capture&) = delete;
    screen_capture& operator=(const screen_capture&) = delete;

    // 初始化屏幕捕获
    void init(int monitor_index = 0, int FPS = 30, bool show = false);

    // 启动屏幕捕获
    bool start();

    // 停止屏幕捕获
    void stop();

    // 检查是否运行中
    bool is_run();

    // 检查是否显示
    bool is_show();

    // 设置显示状态
    void set_show(bool show = false);

    // 获取最新的屏幕截图
    cv::Mat get_image();

    // 获取显示器信息
    std::vector<monitor_info> get_monitors();

    // 切换显示器
    bool switch_monitor(int monitor_index);

private:
    // 初始化 D3D11 设备
    bool init_d3d11();

    // 枚举显示器
    bool enumerate_monitors();

    // 选择显示器
    bool select_monitor(int monitor_index);

    // 初始化 Desktop Duplication
    bool init_desktop_duplication();

    // 捕获线程
    void capture_thread();

    // 捕获一帧
    bool capture_frame();

    // 清理资源
    void cleanup();

    // 将宽字符串转换为字符串
    static std::string convert_wstring_to_string(const std::wstring& wstr);

    // 成员变量
    int monitor_index = 0;          // 显示器索引
    bool is_init = false;           // 初始化状态
    int64_t fps_time;               // 帧率计时器

    std::thread capture_thread_handle; // 捕获线程句柄

    std::mutex mtx_run;             // 运行状态互斥锁
    bool running = false;           // 运行状态

    bool is_show_ = false;          // 显示状态
    std::mutex mtx_show;            // 显示状态互斥锁

    cv::Mat image;                  // 图像
    std::mutex mtx_image;           // 图像互斥锁

    std::mutex mtx_monitors;        // 显示器列表互斥锁
    std::vector<std::unique_ptr<monitor_info>> monitors; // 显示器列表
    monitor_info* selected_monitor = nullptr; // 当前选择的显示器

#ifdef _WIN32
    // DirectX 资源
    ID3D11Device* d3d_device = nullptr;
    ID3D11DeviceContext* d3d_context = nullptr;
    IDXGIDevice* dxgi_device = nullptr;
    IDXGIAdapter* dxgi_adapter = nullptr;
#endif
};

} // namespace CV
