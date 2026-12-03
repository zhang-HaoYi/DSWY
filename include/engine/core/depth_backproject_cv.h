#pragma once

// ==============================================================================
// engine/core/depth_backproject_cv.h —— CV 相机内参 → engine 反投影内参 适配头
//
// 定位：把 CV 分支相机暴露的内参类型 CV::CameraIntrinsics 与 engine 侧存量的
//       engine::core::camera_intrinsics 互相转换，使 CV 相机取到的内参可以直接
//       喂给 depth_backproject.h 的点云反投影，调用方不必手写字段搬运。
//
// C8 硬约束（engine 对 CV 零依赖）：
//   本头全部内容包在 __has_include 守卫内。CV 分支在场时提供转换函数与便捷
//   重载；CV 分支缺席时本头仍可被 include、不报错，只是没有这些函数。
//   engine 的 CMake 不新增 CV 依赖，构建期不感知 CV 是否存在。
//
// 守卫目标刻意选 CV/camera/camera_base.h，不用 CV/camera/realsense_camera.h：
//   内参类型 CameraIntrinsics 定义在 camera_base.h，它是内参类型的准确归属地；
//   realsense_camera.h 不是内参类型的定义处，拿它当判据会让只用到内参的场景
//   多拉一整包与内参无关的相机依赖。
//
// 两侧类型名不同是刻意的，不要为了对齐字段而改成同名：
//   CV 侧 CameraIntrinsics 是新建类型，按 STANDARDS 1.1 用大驼峰；
//   engine 侧 camera_intrinsics 是存量类型（examples/Robot Control 已在使用），
//   按存量容忍原则保持蛇形不改。字段名、顺序、类型与默认值必须两侧一致。
//
// 为什么本头没有 operator=：
//   非成员 operator= 在 C++ 中非法（[over.ass]/1 要求必须是非静态成员函数，
//   MSVC 报 C2801、GCC 同样拒绝）。可行路径（engine 侧转换构造函数 / 成员模板
//   operator=）都必须修改存量 depth_backproject.h，超出本模块边界，且会破坏
//   聚合初始化或静默接受任意同构类型。故改用显式具名函数，语义等价且无静默
//   劫持。改用具名转换函数 to_engine_intrinsics / to_cv_intrinsics，逐字段拷贝
//   语义与双向 operator= 完全等价，调用方写法为 dst = to_engine_intrinsics(src)。
//
// 逐字段拷贝而非 memcpy：
//   两侧是各自独立的类型（没有共享声明），字段顺序若将来只改一侧，memcpy 会
//   静默错位产出脏数据；逐字段拷贝在字段名对不上时直接编译失败，是良性保护。
// ==============================================================================

#include "depth_backproject.h"

#if defined(__has_include)
#if __has_include(<CV/camera/camera_base.h>)

#include <CV/camera/camera_base.h>

namespace engine::core {

/// CV 内参 → engine 内参（逐字段拷贝；不要改成 memcpy，理由见文件头）
inline camera_intrinsics to_engine_intrinsics(const CV::CameraIntrinsics& src) {
    camera_intrinsics dst;
    dst.fx = src.fx;
    dst.fy = src.fy;
    dst.cx = src.cx;
    dst.cy = src.cy;
    dst.width = src.width;
    dst.height = src.height;
    return dst;
}

/// engine 内参 → CV 内参（逐字段拷贝；反向同理）
inline CV::CameraIntrinsics to_cv_intrinsics(const camera_intrinsics& src) {
    CV::CameraIntrinsics dst;
    dst.fx = src.fx;
    dst.fy = src.fy;
    dst.cx = src.cx;
    dst.cy = src.cy;
    dst.width = src.width;
    dst.height = src.height;
    return dst;
}

/// 用 CV 内参直接反投影（内部转成 engine 内参后转调 backproject_depth）
///
/// 与 depth_backproject.h 里的同名重载靠第一个参数的类型区分：本重载收
/// CV::CameraIntrinsics，原重载收 camera_intrinsics，两个类型之间没有隐式
/// 转换，重载解析不会歧义。参数语义（count / max_range / stride_px 与无效值
/// 口径）与原重载逐项相同。
inline std::vector<glm::vec3> backproject_depth(const CV::CameraIntrinsics& k,
                                                const float* depth, size_t count,
                                                float max_range = 0.0f,
                                                int stride_px = 1) {
    return backproject_depth(to_engine_intrinsics(k), depth, count, max_range, stride_px);
}

} // namespace engine::core

#endif
#endif
