# ==============================================================================
# CV 与 rhi::hook 联合聚合库（T3，方案 §6 T3 / C1 / C9 / C14）
# ==============================================================================
# mylib_cv_screenshot_hook 自身不写业务桥接逻辑（C9）：仅聚合链接
# mylib_cv_screenshot + mylib_rhi_hook（PUBLIC），提供统一 API 入口并把
# dx12/opengl/vulkan 三键覆盖为「经 rhi present 钩子抓帧转 cv::Mat」的无参工厂。
#
# 依赖纪律：三目标均显式链接 runtime / runtime_memory / runtime_registry（C14）；
# 本库经 mylib_cv_screenshot PUBLIC 继承 OpenCV 与 MYLIB_CV_HAS_OPENCV 宏，
# 经 mylib_rhi_hook PUBLIC 继承 rhi 抽象面，不另立平行抽象（C16）。
#
# RHI_HOOK_ENABLE 关闭态由 rhi_hook_config.h 从 mylib/debug_profile.h 派生，
# 本库源码用 #if RHI_HOOK_ENABLE 门控所有钩子调用，关闭态走软失败分支（编译通过）。

mylib_add_library(
    NAME cv_screenshot_hook
    TYPE STATIC
    SOURCES screenshot_hook.cpp
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/CV/capture/screenshot_hook/screenshot_hook.h
    DEPENDS cv_screenshot rhi_hook runtime runtime_memory runtime_registry
)
