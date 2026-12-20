// ============================================================================
// @file video_frame.cpp
// @brief 数据集标注 · 视频帧解码与逐帧导航辅助实现
// ----------------------------------------------------------------------------

#include "video_frame.h"
#include "paths.h"

#include <algorithm>
#include <filesystem>
#include <limits>

#ifdef USE_OPENCV
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>
#endif

namespace anno {
namespace video {

namespace fs = std::filesystem;

std::string video_path_for(const project& proj, int video_id) {
    const video_record* found = nullptr;
    for (const auto& v : proj.videos) {
        if (v.id == video_id) { found = &v; break; }
    }
    if (!found || found->file.empty()) return std::string();

    fs::path p = paths::to_fs(found->file);
    if (p.is_absolute()) return paths::from_fs(p);

    fs::path dir = paths::to_fs(proj.image_dir);
    if (dir.empty()) return found->file;
    return paths::from_fs(dir / p);
}

int adjacent_frame_index(const project& proj, int from_index, int direction) {
    if (direction == 0 || from_index < 0 || from_index >= (int)proj.images.size()) return -1;
    const auto& cur = proj.images[from_index];
    if (!cur.is_frame) return -1;

    int best = -1;
    int best_frame = cur.frame_index;
    for (int i = 0; i < (int)proj.images.size(); ++i) {
        const auto& rec = proj.images[i];
        if (!rec.is_frame || rec.video_id != cur.video_id) continue;
        if (direction < 0) {
            if (rec.frame_index < cur.frame_index &&
                (best < 0 || rec.frame_index > best_frame)) {
                best = i;
                best_frame = rec.frame_index;
            }
        } else {
            if (rec.frame_index > cur.frame_index &&
                (best < 0 || rec.frame_index < best_frame)) {
                best = i;
                best_frame = rec.frame_index;
            }
        }
    }
    return best;
}

std::string frame_display_label(const project& proj, const image_record& rec) {
    if (!rec.is_frame) return std::string();
    const video_record* vr = nullptr;
    for (const auto& v : proj.videos) {
        if (v.id == rec.video_id) { vr = &v; break; }
    }
    std::string vid = "v" + std::to_string(rec.video_id);
    if (vr && !vr->file.empty()) {
        std::string f = vr->file;
        size_t slash = f.find_last_of("/\\");
        if (slash != std::string::npos && slash + 1 < f.size()) f = f.substr(slash + 1);
        vid = "视频" + f;
    }
    return vid + " 第" + std::to_string(rec.frame_index) + "帧";
}

bool decode_frame_rgba(const std::string& video_path, int frame_index,
                       std::vector<unsigned char>& out_rgba,
                       int& out_width, int& out_height,
                       std::string* msg) {
    auto fail = [&](const std::string& reason) {
        if (msg) *msg = reason;
        return false;
    };
    out_rgba.clear();
    out_width = out_height = 0;

    if (video_path.empty()) return fail("视频路径为空");
    if (frame_index < 0) return fail("帧序号越界: " + std::to_string(frame_index));
    std::error_code ec;
    if (!fs::is_regular_file(paths::to_fs(video_path), ec)) {
        return fail("视频文件不存在: " + video_path);
    }

#ifdef USE_OPENCV
    cv::VideoCapture cap(video_path);
    if (!cap.isOpened()) return fail("无法打开视频: " + video_path);
    if (!cap.set(cv::CAP_PROP_POS_FRAMES, frame_index)) {
        return fail("帧定位失败: video=" + video_path +
                    " frame_index=" + std::to_string(frame_index));
    }
    cv::Mat frame;
    if (!cap.read(frame) || frame.empty()) {
        return fail("帧解码失败: video=" + video_path +
                    " frame_index=" + std::to_string(frame_index));
    }

    const int w = frame.cols, h = frame.rows;
    if (w <= 0 || h <= 0) return fail("帧尺寸无效");

    cv::Mat rgba;
    cv::cvtColor(frame, rgba, cv::COLOR_BGR2RGBA);
    out_rgba.assign(rgba.data, rgba.data + (size_t)w * h * 4);
    out_width = w;
    out_height = h;
    return true;
#else
    (void)frame_index;
    return fail("OpenCV 未启用，无法解码视频帧");
#endif
}

} // namespace video
} // namespace anno
