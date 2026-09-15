/**
 * @file screen_capture.cpp
 * @brief 屏幕捕获模块实现
 *
 * 使用 DXGI Desktop Duplication API 实现高性能屏幕捕获。
 * D3D11/COM 资源通过 RAII ComPtr 自动管理，不再依赖裸 new/delete/Release。
 * 从原 CV_frame/screen_capture.h（header-only 659 行）迁移。
 */

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "CV/capture/screen_capture.h"
#include "message/print.hpp"

#include <opencv2/highgui.hpp>
#include <windows.h>
#include <d3d11_1.h>
#include <opencv2/imgproc.hpp>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace CV::capture {

// ==================== 构造 / 析构 ====================

ScreenCapture::ScreenCapture(int monitor_index, int fps, bool show) {
    init(monitor_index, fps, show);
}

ScreenCapture::~ScreenCapture() {
    if (!m_is_init) {
        print(MES::_inf, "<CV_ScreenCapture> 未初始化，不执行析构函数");
        return;
    }
    stop();
    cleanup();
}

// ==================== 公有接口 ====================

void ScreenCapture::init(int monitor_index, int fps, bool show) {
    if (m_is_init) {
        print(MES::_err, "<CV_ScreenCapture> 已经初始化");
        return;
    }

    m_is_init = true;
    m_monitor_index = monitor_index;
    m_fps_time = static_cast<int64_t>(1.0 / fps * 1000);
    m_is_show = show;

    if (!init_d3d11()) {
        print(MES::_err, "<CV_ScreenCapture> 初始化 D3D11 设备失败");
        cleanup();
        return;
    }

    if (!enumerate_monitors()) {
        print(MES::_err, "<CV_ScreenCapture> 枚举显示器失败");
        cleanup();
        return;
    }

    if (!select_monitor(monitor_index)) {
        print(MES::_err, "<CV_ScreenCapture> 选择显示器失败");
        cleanup();
        return;
    }

    if (!init_desktop_duplication()) {
        print(MES::_err, "<CV_ScreenCapture> 初始化 Desktop Duplication 失败");
        cleanup();
        return;
    }

    print(MES::_inf, "<CV_ScreenCapture> 初始化成功");
    print(MES::_log, "  显示器: " + m_selected_monitor->info.device_name);
    print(MES::_log, "  分辨率: " + std::to_string(m_selected_monitor->info.width) +
        "x" + std::to_string(m_selected_monitor->info.height));
    print(MES::_log, "  目标帧率: " + std::to_string(1000.0 / m_fps_time) + " FPS");
}

bool ScreenCapture::start() {
    if (!m_is_init) {
        print(MES::_err, "<CV_ScreenCapture> 未初始化");
        return false;
    }
    if (is_run()) {
        print(MES::_war, "<CV_ScreenCapture> 无需重复运行");
        return true;
    }

    m_capture_thread = std::thread(&ScreenCapture::capture_thread_func, this);

    {
        std::lock_guard<std::mutex> lock(m_mtx_run);
        m_running = true;
    }

    return true;
}

void ScreenCapture::stop() {
    if (!is_run()) {
        print(MES::_inf, "<CV_ScreenCapture> 未运行，不需要停止");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_mtx_run);
        m_running = false;
    }

    if (m_capture_thread.joinable()) {
        m_capture_thread.join();
    }

    print(MES::_inf, "<CV_ScreenCapture> 捕获线程已停止");
}

bool ScreenCapture::is_run() {
    std::lock_guard<std::mutex> lock(m_mtx_run);
    return m_running;
}

bool ScreenCapture::is_show() {
    std::lock_guard<std::mutex> lock(m_mtx_show);
    return m_is_show;
}

void ScreenCapture::set_show(bool show) {
    std::lock_guard<std::mutex> lock(m_mtx_show);
    m_is_show = show;
}

cv::Mat ScreenCapture::get_image() {
    std::lock_guard<std::mutex> lock(m_mtx_image);
    if (m_image.empty()) {
        return cv::Mat();
    }
    return m_image.clone();
}

std::vector<MonitorInfo> ScreenCapture::get_monitors() {
    std::lock_guard<std::mutex> lock(m_mtx_monitors);
    std::vector<MonitorInfo> result;
    for (const auto& monitor : m_monitors) {
        result.push_back(monitor->info);
    }
    return result;
}

bool ScreenCapture::switch_monitor(int monitor_index) {
    std::lock_guard<std::mutex> lock(m_mtx_monitors);

    // 释放当前显示器的 Duplication
    if (m_selected_monitor && m_selected_monitor->duplication) {
        m_selected_monitor->duplication->Release();
        m_selected_monitor->duplication = nullptr;
    }

    // 选择新的显示器
    for (auto& monitor : m_monitors) {
        if (monitor->info.index == monitor_index) {
            m_selected_monitor = monitor.get();

            if (!init_desktop_duplication()) {
                print(MES::_err, "<CV_ScreenCapture> 初始化新显示器的 Desktop Duplication 失败");
                return false;
            }

            print(MES::_inf, "<CV_ScreenCapture> 已切换到显示器 " + std::to_string(monitor_index));
            return true;
        }
    }

    print(MES::_err, "<CV_ScreenCapture> 未找到显示器 " + std::to_string(monitor_index));
    return false;
}

// ==================== D3D11 初始化 ====================

bool ScreenCapture::init_d3d11() {
    HRESULT hr = S_OK;

    D3D_FEATURE_LEVEL feature_levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
        D3D_FEATURE_LEVEL_9_3,
        D3D_FEATURE_LEVEL_9_2,
        D3D_FEATURE_LEVEL_9_1
    };

    UINT create_device_flags = 0;
#ifdef _DEBUG
    create_device_flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    D3D_FEATURE_LEVEL feature_level;

    // ComPtr 的 operator& 释放裸指针，直接传入 COM 输出参数
    hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        0,
        create_device_flags,
        feature_levels,
        ARRAYSIZE(feature_levels),
        D3D11_SDK_VERSION,
        &m_d3d_device,
        &feature_level,
        &m_d3d_context
    );

    if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> D3D11CreateDevice 失败: " + std::to_string(hr));
        return false;
    }

    // 获取 DXGI 设备（QueryInterface 要求 void**，ComPtr::operator& 返回 T**，需要 reinterpret_cast）
    hr = m_d3d_device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&m_dxgi_device));
    if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> QueryInterface IDXGIDevice 失败: " + std::to_string(hr));
        return false;
    }

    // 获取 DXGI 适配器
    hr = m_dxgi_device->GetAdapter(&m_dxgi_adapter);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> GetAdapter 失败: " + std::to_string(hr));
        return false;
    }

    print(MES::_log, "<CV_ScreenCapture> D3D11 设备初始化成功，Feature Level: " + std::to_string(feature_level));
    return true;
}

// ==================== 显示器枚举 ====================

bool ScreenCapture::enumerate_monitors() {
    HRESULT hr = S_OK;
    int index = 0;

    const UINT MAX_OUTPUTS = 10;

    for (UINT i = 0; i < MAX_OUTPUTS; i++) {
        IDXGIOutput* output = nullptr;
        hr = m_dxgi_adapter->EnumOutputs(i, &output);

        if (hr == DXGI_ERROR_NOT_FOUND) {
            break;
        }

        if (FAILED(hr)) {
            if (i == 0) {
                print(MES::_err, "<CV_ScreenCapture> 枚举第一个输出失败: " + std::to_string(hr));
                return false;
            }
            continue;
        }

        DXGI_OUTPUT_DESC desc;
        hr = output->GetDesc(&desc);
        if (FAILED(hr)) {
            print(MES::_war, "<CV_ScreenCapture> 获取输出描述失败");
            output->Release();
            continue;
        }

        if (!desc.AttachedToDesktop) {
            output->Release();
            continue;
        }

        auto monitor = std::make_unique<MonitorData>();
        monitor->info.index = index;
        monitor->info.device_name = convert_wstring_to_string(desc.DeviceName);
        monitor->info.x = desc.DesktopCoordinates.left;
        monitor->info.y = desc.DesktopCoordinates.top;
        monitor->info.width = desc.DesktopCoordinates.right - desc.DesktopCoordinates.left;
        monitor->info.height = desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top;
        monitor->info.is_primary = (desc.Monitor != nullptr && index == 0);
        monitor->output = output;
        monitor->duplication = nullptr;

        m_monitors.push_back(std::move(monitor));
        index++;

        print(MES::_log, "<CV_ScreenCapture> 找到显示器: " + m_monitors.back()->info.device_name +
            " (" + std::to_string(m_monitors.back()->info.width) + "x" +
            std::to_string(m_monitors.back()->info.height) + ")" +
            (m_monitors.back()->info.is_primary ? " [主显示器]" : ""));
    }

    if (m_monitors.empty()) {
        print(MES::_err, "<CV_ScreenCapture> 未找到已连接的显示器");
        return false;
    }

    print(MES::_log, "<CV_ScreenCapture> 共找到 " + std::to_string(m_monitors.size()) + " 个显示器");
    return true;
}

bool ScreenCapture::select_monitor(int monitor_index) {
    std::lock_guard<std::mutex> lock(m_mtx_monitors);

    if (m_monitors.empty()) {
        print(MES::_err, "<CV_ScreenCapture> 没有可用的显示器");
        return false;
    }

    if (monitor_index < 0 || monitor_index >= static_cast<int>(m_monitors.size())) {
        print(MES::_war, "<CV_ScreenCapture> 显示器索引 " + std::to_string(monitor_index) +
            " 超出范围，使用显示器 0");
        monitor_index = 0;
    }

    m_selected_monitor = m_monitors[monitor_index].get();
    return true;
}

// ==================== Desktop Duplication ====================

bool ScreenCapture::init_desktop_duplication() {
    if (!m_selected_monitor) {
        print(MES::_err, "<CV_ScreenCapture> 未选择显示器");
        return false;
    }

    HRESULT hr = S_OK;

    IDXGIOutput1* output1 = nullptr;
    hr = m_selected_monitor->output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&output1);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> QueryInterface IDXGIOutput1 失败: " + std::to_string(hr));
        return false;
    }

    // DuplicateOutput 需要裸指针输出参数
    hr = output1->DuplicateOutput(m_d3d_device.get(), &m_selected_monitor->duplication);
    output1->Release();

    if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> DuplicateOutput 失败: " + std::to_string(hr));
        if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) {
            print(MES::_err, "<CV_ScreenCapture> Desktop Duplication API 当前不可用（可能已被其他应用程序占用）");
        }
        return false;
    }

    print(MES::_log, "<CV_ScreenCapture> Desktop Duplication 初始化成功");
    return true;
}

// ==================== 捕获线程 ====================

void ScreenCapture::capture_thread_func() {
    print(MES::_inf, "<CV_ScreenCapture> 捕获线程启动");

    while (true) {
        int64_t start_time = cv::getTickCount();

        if (!is_run()) {
            print(MES::_inf, "<CV_ScreenCapture> 捕获线程收到退出信息");
            break;
        }

        if (!capture_frame()) {
            print(MES::_war, "<CV_ScreenCapture> 捕获失败，尝试重新初始化...");

            if (m_selected_monitor && m_selected_monitor->duplication) {
                m_selected_monitor->duplication->Release();
                m_selected_monitor->duplication = nullptr;
            }

            if (!init_desktop_duplication()) {
                print(MES::_err, "<CV_ScreenCapture> 重新初始化失败，等待 1 秒后重试...");
                std::this_thread::sleep_for(std::chrono::seconds(1));
                continue;
            }
        }

        // 显示图像
        if (is_show()) {
            std::lock_guard<std::mutex> lock(m_mtx_image);
            if (!m_image.empty()) {
                std::string win_name = "Screen Capture - " + std::to_string(m_selected_monitor->info.index);
                cv::imshow(win_name, m_image);
                if (cv::waitKey(1) == 27) {
                    cv::destroyWindow(win_name);
                    set_show(false);
                }
            }
        }

        // 控制帧率
        int64_t end_time = cv::getTickCount();
        int64_t elapsed = (end_time - start_time) / cv::getTickFrequency() * 1000;
        if (elapsed < m_fps_time) {
            std::this_thread::sleep_for(std::chrono::milliseconds(m_fps_time - elapsed));
        }
    }

    print(MES::_inf, "<CV_ScreenCapture> 捕获线程退出");
}

// ==================== 帧捕获 ====================

bool ScreenCapture::capture_frame() {
    if (!m_selected_monitor || !m_selected_monitor->duplication) {
        print(MES::_log, "<CV_ScreenCapture> Duplication 未初始化");
        return false;
    }

    HRESULT hr = S_OK;
    IDXGIResource* resource = nullptr;
    DXGI_OUTDUPL_FRAME_INFO frame_info;

    hr = m_selected_monitor->duplication->AcquireNextFrame(100, &frame_info, &resource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        return true; // 没有新帧，正常
    }
    else if (hr == DXGI_ERROR_ACCESS_LOST) {
        print(MES::_war, "<CV_ScreenCapture> Desktop Duplication 访问丢失");
        m_selected_monitor->duplication->ReleaseFrame();
        return false;
    }
    else if (hr == DXGI_ERROR_INVALID_CALL) {
        print(MES::_err, "<CV_ScreenCapture> AcquireNextFrame 无效调用");
        m_selected_monitor->duplication->ReleaseFrame();
        return false;
    }
    else if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> AcquireNextFrame 失败: " + std::to_string(hr));
        m_selected_monitor->duplication->ReleaseFrame();
        return false;
    }

    // 获取纹理（resource 需要手动 Release）
    ID3D11Texture2D* texture = nullptr;
    hr = resource->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&texture);
    resource->Release();

    if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> QueryInterface ID3D11Texture2D 失败");
        m_selected_monitor->duplication->ReleaseFrame();
        return false;
    }

    D3D11_TEXTURE2D_DESC texture_desc;
    texture->GetDesc(&texture_desc);

    // 创建 CPU 可访问的 staging 纹理
    ID3D11Texture2D* cpu_texture = nullptr;
    D3D11_TEXTURE2D_DESC cpu_desc = texture_desc;
    cpu_desc.Usage = D3D11_USAGE_STAGING;
    cpu_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    cpu_desc.BindFlags = 0;
    cpu_desc.MiscFlags = 0;

    hr = m_d3d_device->CreateTexture2D(&cpu_desc, nullptr, &cpu_texture);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> CreateTexture2D 失败: " + std::to_string(hr));
        texture->Release();
        m_selected_monitor->duplication->ReleaseFrame();
        return false;
    }

    m_d3d_context->CopyResource(cpu_texture, texture);
    texture->Release();

    // 映射到 CPU 内存
    D3D11_MAPPED_SUBRESOURCE mapped_resource;
    hr = m_d3d_context->Map(cpu_texture, 0, D3D11_MAP_READ, 0, &mapped_resource);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_ScreenCapture> Map 失败: " + std::to_string(hr));
        cpu_texture->Release();
        m_selected_monitor->duplication->ReleaseFrame();
        return false;
    }

    // 转换为 OpenCV Mat 并转换色彩空间
    cv::Mat mat(texture_desc.Height, texture_desc.Width, CV_8UC4,
                mapped_resource.pData, mapped_resource.RowPitch);
    cv::Mat bgr_mat;
    cv::cvtColor(mat, bgr_mat, cv::COLOR_BGRA2BGR);

    {
        std::lock_guard<std::mutex> lock(m_mtx_image);
        m_image = bgr_mat.clone();
    }

    // 释放
    m_d3d_context->Unmap(cpu_texture, 0);
    cpu_texture->Release();
    m_selected_monitor->duplication->ReleaseFrame();

    return true;
}

// ==================== 资源清理 ====================

void ScreenCapture::cleanup() {
    // 释放 Desktop Duplication
    if (m_selected_monitor && m_selected_monitor->duplication) {
        m_selected_monitor->duplication->Release();
        m_selected_monitor->duplication = nullptr;
    }

    // 释放所有显示器输出
    for (auto& monitor : m_monitors) {
        if (monitor->output) {
            monitor->output->Release();
            monitor->output = nullptr;
        }
    }
    m_monitors.clear();
    m_selected_monitor = nullptr;

    // ComPtr 自动 Release，手动 reset 确保顺序
    m_dxgi_adapter.reset();
    m_dxgi_device.reset();
    m_d3d_context.reset();
    m_d3d_device.reset();

    print(MES::_log, "<CV_ScreenCapture> 资源已清理");
}

// ==================== 工具函数 ====================

std::string ScreenCapture::convert_wstring_to_string(const std::wstring& wstr) {
    if (wstr.empty()) {
        return std::string();
    }

    int size_needed = WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(),
                                          NULL, 0, NULL, NULL);
    std::string str(size_needed, 0);
    WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(),
                        &str[0], size_needed, NULL, NULL);
    return str;
}

} // namespace CV::capture

#endif // _WIN32
