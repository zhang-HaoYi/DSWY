/**
 * @file screen_capture_dxgi.cpp
 * @brief DXGI Desktop Duplication 屏幕捕获实现
 * 
 * 使用 Windows Desktop Duplication API 实现高性能屏幕捕获
 * 仅在 Windows 平台可用
 */

#ifdef _WIN32

// 定义编译模式宏，避免重复定义
#define CV_FRAME_GPU_COMPILATION

#include "CV_frame/screen_capture_decl.h"
#include <message/print.hpp>
#include <windows.h>
#include <algorithm>

namespace CV {

// ==================== screen_capture 实现 ====================

void screen_capture::init(int monitor_index, int FPS, bool show) {
    if (is_init) {
        print(MES::_err, "<CV_screen_capture> 已经初始化");
        return;
    }

    is_init = true;
    this->monitor_index = monitor_index;
    fps_time = static_cast<int64_t>(1.0 / FPS * 1000);
    is_show_ = show;

    // 初始化 D3D11 设备
    if (!init_d3d11()) {
        print(MES::_err, "<CV_screen_capture> 初始化 D3D11 设备失败");
        cleanup();
        return;
    }

    // 枚举显示器
    if (!enumerate_monitors()) {
        print(MES::_err, "<CV_screen_capture> 枚举显示器失败");
        cleanup();
        return;
    }

    // 选择目标显示器
    if (!select_monitor(monitor_index)) {
        print(MES::_err, "<CV_screen_capture> 选择显示器失败");
        cleanup();
        return;
    }

    // 初始化 Desktop Duplication
    if (!init_desktop_duplication()) {
        print(MES::_err, "<CV_screen_capture> 初始化 Desktop Duplication 失败");
        cleanup();
        return;
    }

    print(MES::_inf, "<CV_screen_capture> 初始化成功");
    print(MES::_log, "  显示器: " + selected_monitor->device_name);
    print(MES::_log, "  分辨率: " + std::to_string(selected_monitor->width) + 
        "x" + std::to_string(selected_monitor->height));
    print(MES::_log, "  目标帧率: " + std::to_string(1000.0 / fps_time) + " FPS");
}

bool screen_capture::start() {
    if (!is_init) {
        print(MES::_err, "<CV_screen_capture> 未初始化");
        return false;
    }
    if (is_run()) {
        print(MES::_war, "<CV_screen_capture> 无需重复运行");
        return true;
    }

    // 启动捕获线程
    capture_thread_handle = std::thread(&screen_capture::capture_thread, this);

    // 设置运行状态
    {
        std::lock_guard<std::mutex> lock(mtx_run);
        running = true;
    }

    return true;
}

void screen_capture::stop() {
    if (!is_run()) {
        print(MES::_inf, "<CV_screen_capture> 未运行，不需要停止");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mtx_run);
        running = false;
    }
    
    if (capture_thread_handle.joinable()) {
        capture_thread_handle.join();
    }

    print(MES::_inf, "<CV_screen_capture> 捕获线程已停止");
}

cv::Mat screen_capture::get_image() {
    std::lock_guard<std::mutex> lock(mtx_image);
    if (image.empty()) {
        return cv::Mat();
    }
    return image.clone();
}

std::vector<monitor_info> screen_capture::get_monitors() {
    std::lock_guard<std::mutex> lock(mtx_monitors);
    std::vector<monitor_info> result;
    for (const auto& monitor : monitors) {
        monitor_info info;
        info.index = monitor->index;
        info.device_name = monitor->device_name;
        info.x = monitor->x;
        info.y = monitor->y;
        info.width = monitor->width;
        info.height = monitor->height;
        info.is_primary = monitor->is_primary;
        result.push_back(info);
    }
    return result;
}

bool screen_capture::switch_monitor(int monitor_index) {
    std::lock_guard<std::mutex> lock(mtx_monitors);
    
    // 释放当前显示器的 Duplication
    if (selected_monitor && selected_monitor->duplication) {
        selected_monitor->duplication->Release();
        selected_monitor->duplication = nullptr;
    }

    // 选择新的显示器
    for (auto& monitor : monitors) {
        if (monitor->index == monitor_index) {
            selected_monitor = monitor.get();
            
            // 初始化新显示器的 Desktop Duplication
            if (!init_desktop_duplication()) {
                print(MES::_err, "<CV_screen_capture> 初始化新显示器的 Desktop Duplication 失败");
                return false;
            }

            print(MES::_inf, "<CV_screen_capture> 已切换到显示器 " + std::to_string(monitor_index));
            return true;
        }
    }

    print(MES::_err, "<CV_screen_capture> 未找到显示器 " + std::to_string(monitor_index));
    return false;
}

bool screen_capture::init_d3d11() {
    HRESULT hr = S_OK;

    // 创建 D3D11 设备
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
    hr = D3D11CreateDevice(
        nullptr, // 默认适配器
        D3D_DRIVER_TYPE_HARDWARE,
        0,
        create_device_flags,
        feature_levels,
        ARRAYSIZE(feature_levels),
        D3D11_SDK_VERSION,
        &d3d_device,
        &feature_level,
        &d3d_context
    );

    if (FAILED(hr)) {
        print(MES::_err, "<CV_screen_capture> D3D11CreateDevice 失败: " + std::to_string(hr));
        return false;
    }

    // 获取 DXGI 设备
    hr = d3d_device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi_device);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_screen_capture> QueryInterface IDXGIDevice 失败: " + std::to_string(hr));
        return false;
    }

    // 获取 DXGI 适配器
    hr = dxgi_device->GetAdapter(&dxgi_adapter);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_screen_capture> GetAdapter 失败: " + std::to_string(hr));
        return false;
    }

    print(MES::_log, "<CV_screen_capture> D3D11 设备初始化成功，Feature Level: " + std::to_string(feature_level));
    return true;
}

bool screen_capture::enumerate_monitors() {
    HRESULT hr = S_OK;
    int index = 0;

    // 枚举所有输出（直接枚举，最大 10 个显示器）
    const UINT MAX_OUTPUTS = 10;
    UINT actual_output_count = 0;

    for (UINT i = 0; i < MAX_OUTPUTS; i++) {
        IDXGIOutput* output = nullptr;
        hr = dxgi_adapter->EnumOutputs(i, &output);
        
        if (hr == DXGI_ERROR_NOT_FOUND) {
            // 没有更多输出了
            break;
        }
        
        if (FAILED(hr)) {
            // 出错了，但可能是正常的（比如某些索引无效）
            if (i == 0) {
                print(MES::_err, "<CV_screen_capture> 枚举第一个输出失败: " + std::to_string(hr));
                return false;
            }
            // 对于其他索引，直接继续
            continue;
        }

        actual_output_count++;

        // 获取输出描述
        DXGI_OUTPUT_DESC desc;
        hr = output->GetDesc(&desc);
        if (FAILED(hr)) {
            print(MES::_war, "<CV_screen_capture> 获取输出描述失败");
            output->Release();
            continue;
        }

        // 检查是否已连接到桌面
        if (!desc.AttachedToDesktop) {
            output->Release();
            continue;
        }

        // 创建显示器信息
        auto monitor = std::make_unique<monitor_info>();
        monitor->index = index;
        monitor->device_name = convert_wstring_to_string(desc.DeviceName);
        monitor->x = desc.DesktopCoordinates.left;
        monitor->y = desc.DesktopCoordinates.top;
        monitor->width = desc.DesktopCoordinates.right - desc.DesktopCoordinates.left;
        monitor->height = desc.DesktopCoordinates.bottom - desc.DesktopCoordinates.top;
        monitor->is_primary = (desc.Monitor != nullptr && index == 0); // 使用 Monitor 句柄判断
        monitor->output = output;
        monitor->duplication = nullptr;

        monitors.push_back(std::move(monitor));
        index++;

        print(MES::_log, "<CV_screen_capture> 找到显示器: " + monitors.back()->device_name + 
            " (" + std::to_string(monitors.back()->width) + "x" + std::to_string(monitors.back()->height) + ")" +
            (monitors.back()->is_primary ? " [主显示器]" : ""));
    }

    if (monitors.empty()) {
        print(MES::_err, "<CV_screen_capture> 未找到已连接的显示器");
        return false;
    }

    print(MES::_log, "<CV_screen_capture> 共找到 " + std::to_string(monitors.size()) + " 个显示器");
    return true;
}

bool screen_capture::select_monitor(int monitor_index) {
    std::lock_guard<std::mutex> lock(mtx_monitors);
    
    if (monitors.empty()) {
        print(MES::_err, "<CV_screen_capture> 没有可用的显示器");
        return false;
    }

    // 如果索引超出范围，使用第一个显示器
    if (monitor_index < 0 || monitor_index >= static_cast<int>(monitors.size())) {
        print(MES::_war, "<CV_screen_capture> 显示器索引 " + std::to_string(monitor_index) + 
            " 超出范围，使用显示器 0");
        monitor_index = 0;
    }

    selected_monitor = monitors[monitor_index].get();
    return true;
}

bool screen_capture::init_desktop_duplication() {
    if (!selected_monitor) {
        print(MES::_err, "<CV_screen_capture> 未选择显示器");
        return false;
    }

    HRESULT hr = S_OK;

    // 获取 IDXGIOutput1
    IDXGIOutput1* output1 = nullptr;
    hr = selected_monitor->output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&output1);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_screen_capture> QueryInterface IDXGIOutput1 失败: " + std::to_string(hr));
        return false;
    }

    // 创建 Desktop Duplication
    hr = output1->DuplicateOutput(d3d_device, &selected_monitor->duplication);
    output1->Release();

    if (FAILED(hr)) {
        print(MES::_err, "<CV_screen_capture> DuplicateOutput 失败: " + std::to_string(hr));
        if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) {
            print(MES::_err, "<CV_screen_capture> Desktop Duplication API 当前不可用（可能已被其他应用程序占用）");
        }
        return false;
    }

    print(MES::_log, "<CV_screen_capture> Desktop Duplication 初始化成功");
    return true;
}

void screen_capture::capture_thread() {
    print(MES::_inf, "<CV_screen_capture> 捕获线程启动");

    int64 start_time, end_time, tmp_time;

    while (true) {
        start_time = cv::getTickCount();

        // 检查运行状态
        if (!is_run()) {
            print(MES::_inf, "<CV_screen_capture> 捕获线程收到退出信息");
            break;
        }

        // 捕获屏幕
        if (!capture_frame()) {
            // 捕获失败，可能需要重新初始化 Desktop Duplication
            print(MES::_war, "<CV_screen_capture> 捕获失败，尝试重新初始化...");
            
            // 释放旧的 Duplication
            if (selected_monitor && selected_monitor->duplication) {
                selected_monitor->duplication->Release();
                selected_monitor->duplication = nullptr;
            }

            // 重新初始化
            if (!init_desktop_duplication()) {
                print(MES::_err, "<CV_screen_capture> 重新初始化失败，等待 1 秒后重试...");
                std::this_thread::sleep_for(std::chrono::seconds(1));
                continue;
            }
        }

        // 显示图像
        if (is_show()) {
            std::lock_guard<std::mutex> lock(mtx_image);
            if (!image.empty()) {
                cv::imshow("Screen Capture - " + std::to_string(selected_monitor->index), image);
                if (cv::waitKey(1) == 27) {
                    cv::destroyWindow("Screen Capture - " + std::to_string(selected_monitor->index));
                    set_show(false);
                }
            }
        }

        // 控制帧率
        end_time = cv::getTickCount();
        tmp_time = (end_time - start_time) / cv::getTickFrequency() * 1000;
        if (tmp_time < fps_time) {
            std::this_thread::sleep_for(std::chrono::milliseconds(fps_time - tmp_time));
        }
    }

    print(MES::_inf, "<CV_screen_capture> 捕获线程退出");
}

bool screen_capture::capture_frame() {
    if (!selected_monitor || !selected_monitor->duplication) {
        print(MES::_log, "<CV_screen_capture> Duplication 未初始化");
        return false;
    }

    HRESULT hr = S_OK;
    IDXGIResource* resource = nullptr;
    DXGI_OUTDUPL_FRAME_INFO frame_info;

    // 获取下一帧（使用 100ms 超时）
    hr = selected_monitor->duplication->AcquireNextFrame(100, &frame_info, &resource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        // 超时，没有新帧，这是正常的
        return true;
    }
    else if (hr == DXGI_ERROR_ACCESS_LOST) {
        // 访问丢失，需要重新初始化
        print(MES::_war, "<CV_screen_capture> Desktop Duplication 访问丢失");
        selected_monitor->duplication->ReleaseFrame();
        return false;
    }
    else if (hr == DXGI_ERROR_INVALID_CALL) {
        // 无效调用，可能是参数问题
        print(MES::_err, "<CV_screen_capture> AcquireNextFrame 无效调用");
        selected_monitor->duplication->ReleaseFrame();
        return false;
    }
    else if (FAILED(hr)) {
        // 其他错误
        print(MES::_err, "<CV_screen_capture> AcquireNextFrame 失败: " + std::to_string(hr));
        selected_monitor->duplication->ReleaseFrame();
        return false;
    }

    // 获取纹理
    ID3D11Texture2D* texture = nullptr;
    hr = resource->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&texture);
    resource->Release();

    if (FAILED(hr)) {
        print(MES::_err, "<CV_screen_capture> QueryInterface ID3D11Texture2D 失败");
        selected_monitor->duplication->ReleaseFrame();
        return false;
    }

    // 获取纹理描述
    D3D11_TEXTURE2D_DESC texture_desc;
    texture->GetDesc(&texture_desc);

    // 创建 CPU 可访问的纹理
    ID3D11Texture2D* cpu_texture = nullptr;
    D3D11_TEXTURE2D_DESC cpu_desc = texture_desc;
    cpu_desc.Usage = D3D11_USAGE_STAGING;
    cpu_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    cpu_desc.BindFlags = 0;
    cpu_desc.MiscFlags = 0;

    hr = d3d_device->CreateTexture2D(&cpu_desc, nullptr, &cpu_texture);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_screen_capture> CreateTexture2D 失败: " + std::to_string(hr));
        texture->Release();
        selected_monitor->duplication->ReleaseFrame();
        return false;
    }

    // 复制纹理到 CPU 可访问的纹理
    d3d_context->CopyResource(cpu_texture, texture);
    texture->Release();

    // 映射纹理到 CPU 内存（不使用 DO_NOT_WAIT，等待 GPU 完成）
    D3D11_MAPPED_SUBRESOURCE mapped_resource;
    hr = d3d_context->Map(cpu_texture, 0, D3D11_MAP_READ, 0, &mapped_resource);
    if (FAILED(hr)) {
        print(MES::_err, "<CV_screen_capture> Map 失败: " + std::to_string(hr));
        cpu_texture->Release();
        selected_monitor->duplication->ReleaseFrame();
        return false;
    }

    // 转换为 OpenCV Mat
    cv::Mat mat(texture_desc.Height, texture_desc.Width, CV_8UC4, mapped_resource.pData, mapped_resource.RowPitch);
    
    // 转换为 BGR 格式
    cv::Mat bgr_mat;
    cv::cvtColor(mat, bgr_mat, cv::COLOR_BGRA2BGR);

    // 更新图像
    {
        std::lock_guard<std::mutex> lock(mtx_image);
        image = bgr_mat.clone();
    }

    // 释放资源
    d3d_context->Unmap(cpu_texture, 0);
    cpu_texture->Release();
    selected_monitor->duplication->ReleaseFrame();

    return true;
}

void screen_capture::cleanup() {
    // 释放 Desktop Duplication
    if (selected_monitor && selected_monitor->duplication) {
        selected_monitor->duplication->Release();
        selected_monitor->duplication = nullptr;
    }

    // 释放所有显示器输出
    for (auto& monitor : monitors) {
        if (monitor->output) {
            monitor->output->Release();
            monitor->output = nullptr;
        }
    }
    monitors.clear();

    // 释放 DXGI 资源
    if (dxgi_adapter) {
        dxgi_adapter->Release();
        dxgi_adapter = nullptr;
    }
    if (dxgi_device) {
        dxgi_device->Release();
        dxgi_device = nullptr;
    }

    // 释放 D3D11 资源
    if (d3d_context) {
        d3d_context->Release();
        d3d_context = nullptr;
    }
    if (d3d_device) {
        d3d_device->Release();
        d3d_device = nullptr;
    }

    print(MES::_log, "<CV_screen_capture> 资源已清理");
}

std::string screen_capture::convert_wstring_to_string(const std::wstring& wstr) {
    if (wstr.empty()) {
        return std::string();
    }

    int size_needed = WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(), NULL, 0, NULL, NULL);
    std::string str(size_needed, 0);
    WideCharToMultiByte(CP_UTF8, 0, &wstr[0], (int)wstr.size(), &str[0], size_needed, NULL, NULL);
    return str;
}

// ==================== 缺失的内联函数实现 ====================

screen_capture::~screen_capture() {
    if (!is_init) {
        print(MES::_inf, "<CV_screen_capture> 未初始化，不执行析构函数");
        return;
    }
    stop();
    cleanup();
}

bool screen_capture::is_run() {
    std::lock_guard<std::mutex> lock(mtx_run);
    return running;
}

bool screen_capture::is_show() {
    std::lock_guard<std::mutex> lock(mtx_show);
    return is_show_;
}

void screen_capture::set_show(bool show) {
    std::lock_guard<std::mutex> lock(mtx_show);
    is_show_ = show;
}

} // namespace CV

#endif // _WIN32
