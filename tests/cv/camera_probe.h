// camera_probe.h
// 实时相机 demo 公共小工具：启动前探测可用相机
// 两个相机 demo 独立编译，各自包含本头文件，保持调用方接口统一
// 探测逻辑直接转发库内置 CV::enumerate_cameras（含读帧校验，
// 能识别 isOpened 但读不出帧的虚拟设备），避免重复实现
#pragma once

#include <vector>
#include "CV/camera/camera_base.h"

namespace cv_demo {

/**
 * @brief 探测可用相机：转发库内置 CV::enumerate_cameras
 * @param max_probe 探测设备索引 0..max_probe-1，默认 5（与原探测范围 0~4 一致）
 * @return 可用相机 id 列表（可能为空：环境可能没有摄像头）
 *
 * 库内 enumerate_cameras 依次尝试打开设备索引并读帧校验，
 * 结果缓存于函数内 static；此处按值拷贝返回，
 * 保持 demo 调用方接口（返回 std::vector<int>）不变。
 */
inline std::vector<int> probe_available_cameras(int max_probe = 5) {
    return CV::enumerate_cameras(max_probe);
}

} // namespace cv_demo
