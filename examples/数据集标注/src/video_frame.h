#pragma once
// ============================================================================
// @file video_frame.h
// @brief 数据集标注 · 视频帧解码与逐帧导航辅助
// ----------------------------------------------------------------------------
// 帧条目以 video_id + frame_index 为准定位真实画面（协议 §5.4，C5）：
// video_id 经 project.videos 查 file_name 得到视频文件，frame_index 经
// cv::VideoCapture::set(CAP_PROP_POS_FRAMES) 定位。帧条目的 file 只是所属视频名，
// 不是定位依据。解码结果输出 RGBA8 内存像素，交 UI 设备 create_texture/update_data
// 直接创建纹理，不落临时图片文件。
// 本模块不依赖 SDL/UI，纯路径与导航函数可在无 OpenCV 环境下单独测试。
// ============================================================================

#include "annotation.h"

#include <string>
#include <vector>

namespace anno {
namespace video {

// 按 video_id 在 project.videos 查 file_name，拼 project.image_dir 得到视频路径。
// 绝对路径的 videos[].file_name 原样使用；返回空串表示未找到该 video_id 或文件名为空。
// C5：不看 image_record::file（帧条目的 file 仅作展示，改名/子前缀不影响定位）。
std::string video_path_for(const project& proj, int video_id);

// 在同一视频（相同 video_id）的帧条目中，取 frame_index 相邻项的 images[] 下标。
// direction = -1 取上一帧（frame_index 最大且小于当前），+1 取下一帧（最小且大于当前）。
// 存储序与 frame_index 序不一致时以 frame_index 为准；无相邻帧返回 -1。
// from_index 必须是 is_frame 条目，否则返回 -1。
int adjacent_frame_index(const project& proj, int from_index, int direction);

// 帧的可辨识显示名，如 视频v1 第3帧；非帧条目返回空串（调用方仍用 file 展示）。
std::string frame_display_label(const project& proj, const image_record& rec);

// 解码视频文件第 frame_index 帧为 RGBA8 像素（OpenCV BGR → RGBA）。
// 成功返回 true 并填 out_rgba（宽高 * 4 字节）、out_width、out_height；
// 失败返回 false 并在 msg 写出明确原因（视频不存在/未找到/定位失败/解码失败/
// OpenCV 未启用），调用方据此降级提示、不崩溃。frame_index 为 0 基。
bool decode_frame_rgba(const std::string& video_path, int frame_index,
                       std::vector<unsigned char>& out_rgba,
                       int& out_width, int& out_height,
                       std::string* msg = nullptr);

} // namespace video
} // namespace anno
