/// @file test_dataset_annotator_video_frame.cpp
/// @brief 数据集标注工具：视频帧解码底座与逐帧导航测试
///
/// 覆盖：帧定位以 video_id + frame_index 为准（C5，非 file_name）；
/// video_path_for 按 videos[].file_name 拼 image_dir；adjacent_frame_index 在同视频
/// 帧条目间按 frame_index 导航；frame_display_label 生成可辨识帧名；
/// decode_frame_rgba 以程序化合成视频取真实帧，逐帧产出不同 RGBA 像素；
/// 失败降级（视频缺失/帧越界/OpenCV 未启用）返回 false 且不崩溃；
/// canvas_view.cpp 源码不变量：帧分支走解码、普通图片仍走 load_texture。

#include <debug/test.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "annotation.h"
#include "video_frame.h"

#ifndef SOURCE_DIR
#define SOURCE_DIR "."
#endif

#ifdef USE_OPENCV
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>
#endif

namespace {

namespace fs = std::filesystem;

std::string u8(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path to_path(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

std::string read_text(const fs::path& p) {
#ifdef _WIN32
    std::ifstream in(p.wstring(), std::ios::binary);
#else
    std::ifstream in(p, std::ios::binary);
#endif
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

fs::path source_dir() { return to_path(SOURCE_DIR); }

// 源码路径含中文目录名：UTF-8 字面量显式构造，避免窄字符多字节页异常
fs::path source_file(const char8_t* relative) {
    return source_dir() / fs::path(std::u8string(relative));
}

// 构造含两条视频、若干帧条目的项目（存储序刻意打乱，验证按 frame_index 而非存储序定位）。
anno::project make_frame_project(const fs::path& image_dir) {
    anno::project p;
    p.name = "帧测试集";
    p.image_dir = u8(image_dir);

    anno::video_record v1;
    v1.id = 1;
    v1.file = "clips/a.mp4";
    v1.frame_count = 5;
    p.videos.push_back(v1);
    anno::video_record v2;
    v2.id = 2;
    v2.file = "clips/b.mp4";
    v2.frame_count = 3;
    p.videos.push_back(v2);

    // 存储序：frame2, frame0, frame4（v1），再插入 v2 的 frame1 干扰
    auto add_frame = [&](const char* file, int vid, int idx) {
        anno::image_record rec;
        rec.is_frame = true;
        rec.file = file;   // 协议 §5.4：帧条目 file = 视频名
        rec.video_id = vid;
        rec.frame_index = idx;
        p.images.push_back(rec);
    };
    add_frame("clips/a.mp4", 1, 2);
    add_frame("clips/a.mp4", 1, 0);
    add_frame("clips/b.mp4", 2, 1);   // 跨视频干扰项
    add_frame("clips/a.mp4", 1, 4);
    return p;
}

} // namespace

// C5：video_path_for 按 video_id → videos[].file_name 拼 image_dir，不看帧条目的 file。
DEBUG_TEST(dataset_annotator_video_frame, video_path_uses_video_id_not_frame_file) {
    anno::project p = make_frame_project(fs::path("D:/datasets/demo/images"));
    std::string path1 = anno::video::video_path_for(p, 1);
    DEBUG_EXPECT_TRUE(contains(path1, "clips/a.mp4"));
    DEBUG_EXPECT_TRUE(contains(path1, "images"));
    std::string path2 = anno::video::video_path_for(p, 2);
    DEBUG_EXPECT_TRUE(contains(path2, "clips/b.mp4"));
    DEBUG_EXPECT_TRUE(path1 != path2);
    // 未登记的 video_id 返回空串
    DEBUG_EXPECT_TRUE(anno::video::video_path_for(p, 99).empty());
    // 帧条目的 file 改名不影响按 video_id 定位
    p.images[0].file = "renamed.mp4";
    DEBUG_EXPECT_TRUE(anno::video::video_path_for(p, p.images[0].video_id) == path1);
}

// 绝对路径的 videos[].file_name 原样使用，不再拼 image_dir。
DEBUG_TEST(dataset_annotator_video_frame, video_path_absolute_kept) {
    anno::project p;
    p.image_dir = "D:/datasets/demo/images";
    anno::video_record v;
    v.id = 7;
    v.file = "E:/media/clip.mp4";
    p.videos.push_back(v);
    DEBUG_EXPECT_STREQ(anno::video::video_path_for(p, 7).c_str(), "E:/media/clip.mp4");
}

// 逐帧导航按 frame_index 而非存储序，且只在同 video_id 内找相邻帧。
DEBUG_TEST(dataset_annotator_video_frame, adjacent_frame_index_by_frame_index) {
    anno::project p = make_frame_project(fs::path("D:/datasets/demo/images"));
    // 存储下标 0=frame2, 1=frame0, 2=v2/frame1, 3=frame4
    DEBUG_EXPECT_EQ(anno::video::adjacent_frame_index(p, 0, -1), 1);   // 上一帧 frame0
    DEBUG_EXPECT_EQ(anno::video::adjacent_frame_index(p, 0, 1), 3);    // 下一帧 frame4（跳过 v2）
    DEBUG_EXPECT_EQ(anno::video::adjacent_frame_index(p, 1, -1), -1);  // frame0 无上一帧
    DEBUG_EXPECT_EQ(anno::video::adjacent_frame_index(p, 3, 1), -1);   // frame4 无下一帧
    DEBUG_EXPECT_EQ(anno::video::adjacent_frame_index(p, 2, 1), -1);   // v2 仅一帧
    // 非帧条目不导航
    p.images[0].is_frame = false;
    DEBUG_EXPECT_EQ(anno::video::adjacent_frame_index(p, 0, 1), -1);
}

// 帧显示名可辨识（含视频与帧序号），普通图片返回空串。
DEBUG_TEST(dataset_annotator_video_frame, frame_display_label) {
    anno::project p = make_frame_project(fs::path("D:/datasets/demo/images"));
    std::string label = anno::video::frame_display_label(p, p.images[0]);
    DEBUG_EXPECT_TRUE(contains(label, "a.mp4"));
    DEBUG_EXPECT_TRUE(contains(label, "第2帧"));
    anno::image_record plain;
    plain.file = "x.jpg";
    DEBUG_EXPECT_TRUE(anno::video::frame_display_label(p, plain).empty());
}

// 程序化合成视频：两帧不同纯色（红/蓝），取真实帧验证逐帧画面不同。
// 视频由 cv::VideoWriter 程序化生成，不读取任何图片字节。
DEBUG_TEST(dataset_annotator_video_frame, decode_real_frames_programmatic_video) {
#ifdef USE_OPENCV
    fs::path dir = fs::temp_directory_path() / "mylib_annotator_video_frame_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    fs::path video = dir / "synthetic.mp4";

    const int w = 64, h = 48;
    cv::VideoWriter writer(u8(video), cv::VideoWriter::fourcc('m', 'p', '4', 'v'),
                           10.0, cv::Size(w, h), true);
    DEBUG_EXPECT_TRUE(writer.isOpened());
    if (!writer.isOpened()) return;
    cv::Mat red(h, w, CV_8UC3, cv::Scalar(0, 0, 255));    // BGR 红
    cv::Mat blue(h, w, CV_8UC3, cv::Scalar(255, 0, 0));   // BGR 蓝
    writer.write(red);
    writer.write(blue);
    writer.release();

    auto decode = [&](int idx, std::vector<unsigned char>& out, int& ow, int& oh) {
        std::string err;
        bool ok = anno::video::decode_frame_rgba(u8(video), idx, out, ow, oh, &err);
        DEBUG_EXPECT_TRUE(ok);
        return ok;
    };
    std::vector<unsigned char> f0, f1;
    int w0 = 0, h0 = 0, w1 = 0, h1 = 0;
    if (!decode(0, f0, w0, h0)) return;
    if (!decode(1, f1, w1, h1)) return;
    DEBUG_EXPECT_EQ(w0, w);
    DEBUG_EXPECT_EQ(h0, h);
    DEBUG_EXPECT_EQ((int)f0.size(), w * h * 4);
    DEBUG_EXPECT_EQ((int)f1.size(), w * h * 4);
    // 第 0 帧应偏红（R 大、B 小），第 1 帧应偏蓝（B 大、R 小）；RGBA 布局
    DEBUG_EXPECT_TRUE(f0[0] > 200 && f0[2] < 50);
    DEBUG_EXPECT_TRUE(f1[0] < 50 && f1[2] > 200);
    // 两帧像素不同（钉住 C5：frame_index 决定画面）
    DEBUG_EXPECT_TRUE(f0 != f1);

    fs::remove_all(dir, ec);
#else
    // OpenCV 未启用时明确降级，不崩溃
    std::vector<unsigned char> out;
    int w = 0, h = 0;
    std::string err;
    DEBUG_EXPECT_FALSE(anno::video::decode_frame_rgba("whatever.mp4", 0, out, w, h, &err));
    DEBUG_EXPECT_TRUE(contains(err, "OpenCV"));
#endif
}

// 失败降级：视频不存在、帧序号为负返回 false，带明确原因，不崩溃。
DEBUG_TEST(dataset_annotator_video_frame, decode_failure_degrades) {
    std::vector<unsigned char> out;
    int w = 0, h = 0;
    std::string err;
    DEBUG_EXPECT_FALSE(anno::video::decode_frame_rgba("", 0, out, w, h, &err));
    DEBUG_EXPECT_TRUE(contains(err, "空"));
    DEBUG_EXPECT_FALSE(anno::video::decode_frame_rgba(
        fs::temp_directory_path().string() + "/definitely_missing_video_xyz.mp4", 0,
        out, w, h, &err));
    DEBUG_EXPECT_TRUE(contains(err, "不存在"));
    DEBUG_EXPECT_FALSE(anno::video::decode_frame_rgba("x.mp4", -1, out, w, h, &err));
    DEBUG_EXPECT_TRUE(contains(err, "越界"));
    DEBUG_EXPECT_TRUE(out.empty());
}

// 源码不变量：帧分支走 video 解码 + create_texture/update_data（内存纹理，不落临时文件），
// 普通图片仍走 load_texture 静态图路径；导航经 adjacent_frame_index。
DEBUG_TEST(dataset_annotator_video_frame, canvas_source_invariants) {
    std::string canvas = read_text(source_file(
        u8"examples/数据集标注/src/canvas_view.cpp"));
    DEBUG_EXPECT_TRUE(contains(canvas, "if (rec.is_frame)"));
    DEBUG_EXPECT_TRUE(contains(canvas, "decode_frame_rgba"));
    DEBUG_EXPECT_TRUE(contains(canvas, "create_texture"));
    DEBUG_EXPECT_TRUE(contains(canvas, "update_data"));
    DEBUG_EXPECT_TRUE(contains(canvas, "load_texture(path)"));  // 普通图片零回归
    DEBUG_EXPECT_TRUE(contains(canvas, "adjacent_frame_index"));
    // 帧解码按 video_id+frame_index，不按 rec.file
    std::string vf = read_text(source_file(u8"examples/数据集标注/src/video_frame.cpp"));
    DEBUG_EXPECT_TRUE(contains(vf, "CAP_PROP_POS_FRAMES"));
    DEBUG_EXPECT_TRUE(contains(vf, "video_path_for"));
    DEBUG_EXPECT_TRUE(contains(vf, "frame_index"));
}

// 所有权回归（阻断缺陷）：帧纹理必须由单一控制块拥有，current_tex_ 与 textures_[key]
// 共享该控制块；不得从裸指针另建 shared_ptr（否则双重拥有→use-after-free/double free）。
//
// 覆盖边界：canvas_view 依赖 ui::scene / 设备后端（SDL2/RHI）才能实例化，本测试目标
// 按既有 CMake 口径只链接 annotation.cpp + video_frame.cpp，无法直接实例化画布。
// 因此分两层验证：
//   1) 运行时：对修复所依赖的 shared_ptr 控制块共享语义钉不变量（缓存持有者 + current
//      引用共享同一控制块；切帧重置 current 不影响缓存；清缓存置空 current 后对象析构
//      一次、无悬垂/重复释放）。这一语义正是补丁替换缺陷代码所采用的机制。
//   2) 源码不变量：钉住帧分支按共享控制块赋值、缓存命中返回共享句柄、失败返回空句柄、
//      且清理顺序为先 current_tex_.reset() 再 textures_.clear()（见下一用例）。
// 共享控制块运行时探针：析构计数用于验证对象恰好析构一次（无 double free）。
int g_ownership_deletions = 0;

DEBUG_TEST(dataset_annotator_video_frame, frame_texture_shared_control_block) {
    // 运行时：模拟 textures_[key] 与 current_tex_ 共享同一控制块。
    // 自定义删除器每删除一次计数，钉住“切帧/清缓存全程只析构一次”。
    g_ownership_deletions = 0;
    auto* raw = new int(42);
    auto cached = std::shared_ptr<int>(raw, [](int* p) {
        ++g_ownership_deletions;
        delete p;
    });                                               // 模拟 textures_[key] = shared

    auto current = cached;                            // 正确路径：拷贝赋值共享控制块
    DEBUG_EXPECT_EQ(cached.use_count(), 2);
    DEBUG_EXPECT_EQ(current.get(), raw);
    DEBUG_EXPECT_TRUE(cached == current);             // shared_ptr 相等 ⇒ 同一控制块

    // 切帧：current_tex_.reset() 只减自身引用，缓存仍持有对象（不悬垂）。
    current.reset();
    DEBUG_EXPECT_EQ(cached.use_count(), 1);
    DEBUG_EXPECT_EQ(*cached, 42);                     // 缓存对象仍有效，可安全读取
    DEBUG_EXPECT_EQ(g_ownership_deletions, 0);        // 尚未析构

    // 再次切回该帧：从缓存拷贝赋值，仍共享同一控制块（不另建）。
    current = cached;
    DEBUG_EXPECT_TRUE(cached == current);
    DEBUG_EXPECT_EQ(cached.use_count(), 2);

    // 清缓存：先重置 current 再清缓存（安全顺序），对象恰好析构一次。
    current.reset();
    DEBUG_EXPECT_EQ(g_ownership_deletions, 0);
    cached.reset();
    DEBUG_EXPECT_EQ(g_ownership_deletions, 1);        // 恰好一次，无 double free
}

// 源码不变量：帧纹理所有权与清理顺序的补丁形态（阻断缺陷回归钉子）。
DEBUG_TEST(dataset_annotator_video_frame, canvas_frame_texture_ownership_invariants) {
    std::string h = read_text(source_file(u8"examples/数据集标注/src/canvas_view.h"));
    std::string cpp = read_text(source_file(u8"examples/数据集标注/src/canvas_view.cpp"));

    // frame_texture 返回 shared_ptr，失败返回空 shared_ptr（非裸指针）。
    DEBUG_EXPECT_TRUE(contains(h, "std::shared_ptr<ui::ui_texture> frame_texture("));
    DEBUG_EXPECT_TRUE(contains(cpp, "std::shared_ptr<ui::ui_texture> canvas_view::frame_texture("));

    // 帧分支直接赋值共享句柄（禁止从裸指针另建 shared_ptr）。
    DEBUG_EXPECT_TRUE(contains(cpp, "current_tex_ = frame_texture(rec);"));
    DEBUG_EXPECT_FALSE(contains(cpp, "std::shared_ptr<ui::ui_texture>(frame_texture(rec))"));

    // 缓存命中返回共享句柄（共享控制块），新纹理也以 shared_ptr 返回；失败返回空句柄。
    DEBUG_EXPECT_TRUE(contains(cpp, "if (it != textures_.end()) return it->second;"));
    DEBUG_EXPECT_TRUE(contains(cpp, "return shared;"));
    DEBUG_EXPECT_TRUE(contains(cpp, "return {};"));

    // 清理顺序：current_tex_.reset() 出现在 textures_.clear() 之前（set_project 与 clear_texture_cache）。
    auto reset_before_clear = [&](const char* anchor) {
        size_t a = cpp.find(anchor);
        if (a == std::string::npos) return false;
        size_t r = cpp.find("current_tex_.reset();", a);
        size_t c = cpp.find("textures_.clear();", a);
        return r != std::string::npos && c != std::string::npos && r < c;
    };
    DEBUG_EXPECT_TRUE(reset_before_clear("void canvas_view::set_project("));
    DEBUG_EXPECT_TRUE(reset_before_clear("void canvas_view::clear_texture_cache()"));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
