#pragma once
// ============================================================================
// @file annotation.h
// @brief 数据集标注 · 数据模型与持久化
// ----------------------------------------------------------------------------
// 标签定义、标注框、图像记录、项目聚合；JSON 读写（parser::json），
// YOLO / VOC XML / CSV 三种导出（file 模块落盘）。
// ============================================================================

#include <string>
#include <vector>
#include <cstdint>

namespace anno {

// ---- 标签定义 ----
struct label_def {
    int id = 0;
    std::string name;
    std::uint32_t color = 0x00C2B2;   // RGB hex
};

// ---- 框类型：普通框允许打点，保护框（保护作物）不允许打点 ----
enum class box_kind : int {
    normal = 0,
    protected_box = 1
};

// ---- 关键点精度类型（两类归属点都具备）----
enum class point_kind : int {
    accurate = 0,   // 准确点
    occluded = 1    // 遮挡点
};

// ---- 关键点归属类型 ----
enum class point_role : int {
    attached = 0,   // 附属关键点：跟随框，coco-pose-json 专属，每框至多 1 个
    normal = 1      // 普通关键点：YOLO 语义，每框不限数量（导出规则待定）
};

// ---- 关键点（归属 × 精度 两维正交）----
// 附属点导出到 coco-pose-json 时槽位由所属框的类别决定；
// 每点带图内唯一 id，v 映射（准确/遮挡 → 1/2）只在导出期按开关决定。
struct keypoint {
    int id = 0;
    double x = 0, y = 0;   // double 保证外部数据集导入后逐位回导
    point_kind kind = point_kind::accurate;
    point_role role = point_role::attached;   // 旧数据缺字段按附属点回读
};

// ---- 标注框（图像像素坐标，左上原点）----
struct bbox {
    int label_id = 0;
    double x = 0, y = 0, w = 0, h = 0;   // double 保证外部数据集导入后逐位回导
    box_kind kind = box_kind::normal;
    std::vector<keypoint> points;   // 框上的关键点（保护框禁止打点）

    bool has_point() const { return !points.empty(); }
    // 附属关键点（每框至多 1 个）；无则返回 nullptr
    const keypoint* attached_point() const {
        for (const auto& p : points)
            if (p.role == point_role::attached) return &p;
        return nullptr;
    }
};

// ---- 单张图像 ----
struct image_record {
    std::string file;                 // 相对文件名（UTF-8）
    int width = 0;                    // 加载后回填
    int height = 0;
    std::vector<bbox> boxes;
    // 视频帧条目：video_id 指向 videos[]，frame_index 为 0 基帧序号；
    // 普通图片两字段缺省，file 仍为图片名；帧条目的 file 为所属视频文件名。
    bool is_frame = false;
    int video_id = 0;
    int frame_index = 0;
    // 数据集划分（train/val/test 等）：导入期从源 images[].split 保留，
    // 保存/导出写回该真实值（缺失时写端回退 train 缺省口径）。
    std::string split = "train";
};

// ---- 视频元数据（协议字段落地；库内无逐帧解码 API，帧看作图片复用标注逻辑）----
struct video_record {
    int id = 0;
    std::string file;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    int frame_count = 0;
    std::string split;
};

// ---- 项目聚合 ----
class project {
public:
    std::string name = "未命名数据集";
    std::string image_dir;            // 图片目录（UTF-8）
    std::vector<label_def> labels;
    std::vector<image_record> images;
    std::vector<video_record> videos;  // 多视频登记（帧即图片，标注挂 image_id）
    // coco-pose-json 的 v 映射反转开关：false = 准确点1/遮挡点2（当前框架约定），
    // true = 准确点2/遮挡点1（标准 COCO 语义）。只影响导出，不影响标注数据。
    bool kpt_v_invert = false;

    // 被打开数据集的源标注文件路径（UTF-8）。非空时所有保存原地写回此路径，
    // 不再写 res/temp 工作文件；为空表示从头标注（首次保存需弹窗定路径）。
    std::string source_path;
    // 源数据集内部结构口径：true = legacy coco-pose-json（写出不带 protocol、v 不翻转），
    // false = DSWY（写出带 info.protocol/protocol_version）。
    bool source_is_legacy = false;
    // 打开数据集时嗅探出的 v 口径：准确点对应的数值（默认 1；魔改文件2 为 2）。
    // 写回时据此把标注点还原为源文件的 v 值，结构保真、不强制翻转。
    int source_v_accurate = 1;

    // 标签管理
    int add_label(const std::string& label_name);
    bool rename_label(int id, const std::string& label_name);
    bool remove_label(int id);        // 同时移除引用该标签的标注框
    const label_def* find_label(int id) const;
    std::string label_name(int id) const;
    std::uint32_t label_color(int id) const;

    // 图像集合
    int find_image(const std::string& file) const;
    int annotated_count() const;

    // 设置第 index 张图/帧的数据集划分（train/val/test，空串按 train 缺省口径）。
    // UI 的划分切换入口统一走这里写回 image_record::split，导出与原地保存再读同一字段。
    // 帧条目与普通图片共用本接口（帧即 image_record，仅多 is_frame/video_id/frame_index）。
    // 返回 false 表示 index 越界；返回 true 表示已写入。
    bool set_image_split(int index, const std::string& split);

    // 扫描目录加载图片（jpg/png/bmp/webp/tiff），按文件名排序；
    // 已有同名记录保留标注。成功后 image_dir = dir。
    bool load_image_dir(const std::string& dir, std::string* err = nullptr);

    // 按 image_dir 增量补扫磁盘上标注文件未登记的图片与视频：
    // 目录存在但 images[] 无对应条目的文件，新建空 boxes 的 image_record 追加进列表；
    // 已匹配条目（精确 file 或 basename）不动其标注。视频作为普通待标注条目进入 images[]，
    // 与 videos[]/帧条目共存：本函数不写 videos[]、不设 is_frame，仅让新视频文件可见。
    // 返回本次新增条目数。重复调用不会重复添加。
    int rescan_image_dir();

    // 追加指定图片文件（绝对路径，可来自多个目录）；
    // image_dir 为空时取第一张所在目录。
    bool add_image_files(const std::vector<std::string>& files, std::string* err = nullptr);

    // 旧位置： <image_dir>/annotations.json（历史兼容，仅作读取回退）
    std::string default_project_file() const;
    // 标注临时工作文件：<程序目录>/res/temp/<图片目录路径哈希>/annotations.json
    std::string working_file() const;
    // 本次保存的目标路径：有 source_path 时即其自身，否则为空（从头标注需先定路径）
    std::string save_target() const;
    bool save(const std::string& path, std::string* err = nullptr) const;
    bool load(const std::string& path, std::string* err = nullptr);   // 覆盖式载入

    // 从 txt 导入标签表（每行一个标签名）
    static bool load_labels_file(const std::string& path,
                                 std::vector<label_def>& out,
                                 std::string* err = nullptr);

    // 导出
    bool export_yolo(const std::string& out_dir, std::string* err = nullptr) const;
    bool export_voc(const std::string& out_dir, std::string* err = nullptr) const;
    bool export_csv(const std::string& out_file, std::string* err = nullptr) const;
};

// 调色板：按序号生成稳定颜色
std::uint32_t palette_color(int index);

// XML 转义
std::string xml_escape(const std::string& s);

} // namespace anno
