// ============================================================================
// @file annotation.cpp
// @brief 数据集标注 · 数据模型与持久化实现
// ----------------------------------------------------------------------------

#include "annotation.h"

#include <parser/json/json_value.h>
#include "paths.h"
#include <file/file.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
    #define NOMINMAX
    #endif
    #include <windows.h>
#endif

namespace anno {

namespace fs = std::filesystem;

// ---- UTF-8 / std::filesystem::path 转换：复用 paths（u8string，编码安全）----
using anno::paths::to_fs;
using anno::paths::from_fs;

static std::string lower_ext(const std::string& name) {
    auto pos = name.find_last_of('.');
    if (pos == std::string::npos) return {};
    std::string e = name.substr(pos);
    std::transform(e.begin(), e.end(), e.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return e;
}

static bool is_image_ext(const std::string& name) {
    static const std::set<std::string> kExts = {
        ".jpg", ".jpeg", ".png", ".bmp", ".webp", ".tif", ".tiff"};
    return kExts.count(lower_ext(name)) > 0;
}

static bool is_video_ext(const std::string& name) {
    static const std::set<std::string> kExts = {
        ".mp4", ".avi", ".mov", ".mkv", ".flv", ".wmv", ".m4v", ".mpg", ".mpeg", ".3gp"};
    return kExts.count(lower_ext(name)) > 0;
}

static bool is_scannable_media(const std::string& name) {
    return is_image_ext(name) || is_video_ext(name);
}

static std::string media_basename(const std::string& file) {
    auto pos = file.find_last_of("/\\");
    return (pos == std::string::npos) ? file : file.substr(pos + 1);
}

static std::string file_stem(const std::string& file) {
    auto pos = file.find_last_of("/\\");
    std::string base = (pos == std::string::npos) ? file : file.substr(pos + 1);
    pos = base.find_last_of('.');
    return (pos == std::string::npos) ? base : base.substr(0, pos);
}

static std::string to_hex6(std::uint32_t rgb) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%06X", rgb & 0xFFFFFFu);
    return std::string(buf);
}

static std::uint32_t from_hex6(const std::string& s) {
    std::uint32_t v = 0;
    for (char c : s) {
        if (c == '#') continue;
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (std::uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (std::uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (std::uint32_t)(c - 'A' + 10);
    }
    return v & 0xFFFFFFu;
}

std::uint32_t palette_color(int index) {
    // 固定调色板：高饱和、深浅背景都可读
    static const std::uint32_t kPalette[] = {
        0x00C2B2, 0xFF6B6B, 0x4D96FF, 0xFFD166, 0x9B5DE5,
        0xF15BB5, 0x2EC4B6, 0xFF9F1C, 0x8AC926, 0x1982C4,
        0xE71D36, 0x6A994E, 0xBC6C25, 0x8338EC, 0xFB5607};
    int n = (int)(sizeof(kPalette) / sizeof(kPalette[0]));
    return kPalette[((index % n) + n) % n];
}

std::string xml_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out += c; break;
        }
    }
    return out;
}

// ---- 标签管理 ----
int project::add_label(const std::string& label_name) {
    int id = 0;
    for (const auto& l : labels) id = std::max(id, l.id + 1);
    label_def def;
    def.id = id;
    def.name = label_name.empty() ? ("类别" + std::to_string(id + 1)) : label_name;
    def.color = palette_color((int)labels.size());
    labels.push_back(def);
    return id;
}

bool project::rename_label(int id, const std::string& label_name) {
    for (auto& l : labels) {
        if (l.id == id) {
            if (!label_name.empty()) l.name = label_name;
            return true;
        }
    }
    return false;
}

bool project::remove_label(int id) {
    auto it = std::remove_if(labels.begin(), labels.end(),
                             [id](const label_def& l) { return l.id == id; });
    if (it == labels.end()) return false;
    labels.erase(it, labels.end());
    for (auto& img : images) {
        auto& boxes = img.boxes;
        boxes.erase(std::remove_if(boxes.begin(), boxes.end(),
                                   [id](const bbox& b) { return b.label_id == id; }),
                    boxes.end());
    }
    return true;
}

const label_def* project::find_label(int id) const {
    for (const auto& l : labels)
        if (l.id == id) return &l;
    return nullptr;
}

std::string project::label_name(int id) const {
    const label_def* l = find_label(id);
    return l ? l->name : ("#" + std::to_string(id));
}

std::uint32_t project::label_color(int id) const {
    const label_def* l = find_label(id);
    return l ? l->color : palette_color(0);
}

int project::find_image(const std::string& file) const {
    for (int i = 0; i < (int)images.size(); ++i)
        if (images[i].file == file) return i;
    return -1;
}

// 补扫去重：先按整串精确匹配（find_image），再按 basename 兜底，兼容标注文件里
// 带 train/ 等子目录前缀的 file_name 与磁盘扁平目录里的同名文件。
static int find_image_media(const project& proj, const std::string& file) {
    int exact = proj.find_image(file);
    if (exact >= 0) return exact;
    std::string base = media_basename(file);
    for (int i = 0; i < (int)proj.images.size(); ++i)
        if (media_basename(proj.images[i].file) == base) return i;
    return -1;
}

int project::annotated_count() const {
    int n = 0;
    for (const auto& img : images)
        if (!img.boxes.empty()) ++n;
    return n;
}

bool project::set_image_split(int index, const std::string& split) {
    if (index < 0 || index >= (int)images.size()) return false;
    // 统一约定：train/val/test 自由字符串；空串归一为 train 缺省口径，
    // 与保存/导出侧的回退保持一致（DSWY 的 build_instances_json 亦按此口径）。
    images[index].split = split.empty() ? "train" : split;
    return true;
}

bool project::load_image_dir(const std::string& dir, std::string* err) {
    std::error_code ec;
    fs::path root = to_fs(dir);
    if (!fs::is_directory(root, ec)) {
        if (err) *err = "目录不存在: " + dir;
        return false;
    }
    std::vector<std::string> files;
    fs::directory_iterator it(root, ec), end;
    while (!ec && it != end) {
        const auto& entry = *it;
        std::error_code tec;
        if (entry.is_regular_file(tec)) {
            std::string name = from_fs(entry.path().filename());
            if (is_image_ext(name)) files.push_back(name);
        }
        it.increment(ec);
    }
    std::sort(files.begin(), files.end());

    // 保留已有标注
    std::vector<image_record> merged;
    merged.reserve(files.size());
    for (auto& f : files) {
        int old = find_image(f);
        if (old >= 0) merged.push_back(images[old]);
        else {
            image_record rec;
            rec.file = f;
            merged.push_back(rec);
        }
    }
    images = std::move(merged);
    image_dir = dir;
    return true;
}

int project::rescan_image_dir() {
    if (image_dir.empty()) return 0;
    std::error_code ec;
    fs::path root = to_fs(image_dir);
    if (!fs::is_directory(root, ec)) return 0;

    std::vector<std::string> files;
    fs::directory_iterator it(root, ec), end;
    while (!ec && it != end) {
        const auto& entry = *it;
        std::error_code tec;
        if (entry.is_regular_file(tec)) {
            std::string name = from_fs(entry.path().filename());
            if (is_scannable_media(name)) files.push_back(name);
        }
        it.increment(ec);
    }
    std::sort(files.begin(), files.end());

    int added = 0;
    for (const auto& f : files) {
        if (find_image_media(*this, f) >= 0) continue;
        image_record rec;
        rec.file = f;
        images.push_back(std::move(rec));
        ++added;
    }
    return added;
}

bool project::add_image_files(const std::vector<std::string>& files, std::string* err) {
    int added = 0;
    for (const auto& abs_path : files) {
        fs::path p = to_fs(abs_path);
        std::string name = from_fs(p.filename());
        if (!is_image_ext(name)) continue;
        if (find_image(name) >= 0) continue;
        image_record rec;
        rec.file = name;
        images.push_back(rec);
        ++added;
        if (image_dir.empty()) image_dir = from_fs(p.parent_path());
    }
    if (added == 0 && err) *err = "没有可添加的图片（可能重复或格式不支持）";
    return added > 0;
}

std::string project::default_project_file() const {
    if (image_dir.empty()) return {};
    fs::path p = to_fs(image_dir);
    return from_fs(p / "annotations.json");
}

std::string project::working_file() const {
    if (image_dir.empty()) return {};
    fs::path dir = paths::temp_dir_for(image_dir);
    // source_path.txt 记录原始图片目录，便于人工在 res/temp 下反查
    fs::path marker = dir / "source_path.txt";
    if (!fs::exists(marker)) {
        file::write_options opts;
        opts.create_parents = true;
        file::write_text(marker, image_dir + "\n", opts);
    }
    return from_fs(dir / "annotations.json");
}

std::string project::save_target() const {
    // 打开已有数据集：保存目标就是被打开数据集自身（含静默自动保存）。
    // 无源路径（从头标注）：返回空，由调用方首次弹窗确定路径。
    return source_path;
}

// ---- 持久化 ----
bool project::save(const std::string& path, std::string* err) const {
    using parser::json::json_value;
    try {
        json_value root;
        root["format"] = json_value("dataset-annotator/1");
        root["project_name"] = json_value(name);

        json_value::array_type labels_items;
        for (const auto& l : labels) {
            json_value item;
            item["id"] = json_value(l.id);
            item["name"] = json_value(l.name);
            item["color"] = json_value(to_hex6(l.color));
            labels_items.push_back(item);
        }
        root["labels"] = json_value(labels_items);

        json_value::array_type images_items;
        for (const auto& img : images) {
            json_value item;
            item["file"] = json_value(img.file);
            item["width"] = json_value(img.width);
            item["height"] = json_value(img.height);
            json_value::array_type boxes_items;
            for (const auto& b : img.boxes) {
                json_value bj;
                bj["label"] = json_value(b.label_id);
                // 保存浮点原值：外部数据集（COCO-Pose）导入后需按原坐标回导，
                // 取整会引入最大 0.5px 偏差（load 端本就按浮点读取）
                bj["x"] = json_value((double)b.x);
                bj["y"] = json_value((double)b.y);
                bj["w"] = json_value((double)b.w);
                bj["h"] = json_value((double)b.h);
                bj["kind"] = json_value((int)b.kind);   // 0=普通框 1=保护框
                json_value::array_type pts_items;
                for (const auto& p : b.points) {
                    json_value pj;
                    pj["id"] = json_value(p.id);
                    pj["x"] = json_value(p.x);
                    pj["y"] = json_value(p.y);
                    pj["kind"] = json_value((int)p.kind);   // 0=准确点 1=遮挡点
                    pj["role"] = json_value((int)p.role);   // 0=附属点 1=普通点
                    pts_items.push_back(pj);
                }
                bj["points"] = json_value(pts_items);
                boxes_items.push_back(bj);
            }
            item["boxes"] = json_value(boxes_items);
            images_items.push_back(item);
        }
        root["images"] = json_value(images_items);
        root["kpt_v_invert"] = json_value(kpt_v_invert);

        file::write_options wopts;
        wopts.create_parents = true;
        auto wr = file::write_text(to_fs(path), root.serialize(), wopts);
        if (!wr.ok()) {
            if (err) *err = wr.error_string();
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

bool project::load(const std::string& path, std::string* err) {
    using parser::json::json_value;
    auto rd = file::read_text(to_fs(path));
    if (!rd.ok()) {
        if (err) *err = rd.error_string();
        return false;
    }
    try {
        json_value root = json_value::parse(rd.value());
        if (!root.is_object()) {
            if (err) *err = "JSON 根节点不是对象";
            return false;
        }

        std::vector<label_def> new_labels;
        const json_value& labels_v = root["labels"];
        if (labels_v.is_array()) {
            for (const auto& item : labels_v.as_array()) {
                label_def l;
                if (!item["id"].is_null()) l.id = item["id"].as_int();
                else l.id = (int)new_labels.size();
                if (item["name"].is_string()) l.name = item["name"].as_string();
                if (item["color"].is_string()) l.color = from_hex6(item["color"].as_string());
                else l.color = palette_color((int)new_labels.size());
                new_labels.push_back(l);
            }
        }
        labels = new_labels;

        std::vector<image_record> new_images;
        const json_value& images_v = root["images"];
        if (images_v.is_array()) {
            for (const auto& item : images_v.as_array()) {
                image_record rec;
                if (item["file"].is_string()) rec.file = item["file"].as_string();
                if (item["width"].is_number()) rec.width = item["width"].as_int();
                if (item["height"].is_number()) rec.height = item["height"].as_int();
                const json_value& boxes_v = item["boxes"];
                if (boxes_v.is_array()) {
                    for (const auto& bj : boxes_v.as_array()) {
                        bbox b;
                        if (bj["label"].is_number()) b.label_id = bj["label"].as_int();
                        if (bj["x"].is_number()) b.x = bj["x"].as_number();
                        if (bj["y"].is_number()) b.y = bj["y"].as_number();
                        if (bj["w"].is_number()) b.w = bj["w"].as_number();
                        if (bj["h"].is_number()) b.h = bj["h"].as_number();
                        if (bj["kind"].is_number())
                            b.kind = (bj["kind"].as_int() == 1) ? box_kind::protected_box
                                                                 : box_kind::normal;
                        const json_value& pts_v = bj["points"];
                        if (pts_v.is_array()) {
                            for (const auto& pj : pts_v.as_array()) {
                                keypoint p;
                                if (pj["id"].is_number()) p.id = pj["id"].as_int();
                                if (pj["x"].is_number()) p.x = pj["x"].as_number();
                                if (pj["y"].is_number()) p.y = pj["y"].as_number();
                                if (pj["kind"].is_number())
                                    p.kind = (pj["kind"].as_int() == 1) ? point_kind::occluded
                                                                        : point_kind::accurate;
                                // 旧工作文件无 role 字段：按附属点回读，语义不变
                                if (pj["role"].is_number())
                                    p.role = (pj["role"].as_int() == 1) ? point_role::normal
                                                                        : point_role::attached;
                                b.points.push_back(p);
                            }
                        }
                        rec.boxes.push_back(b);
                    }
                }
                new_images.push_back(std::move(rec));
            }
        }
        images = std::move(new_images);

        const json_value& name_v = root["project_name"];
        if (name_v.is_string()) name = name_v.as_string();
        const json_value& inv_v = root["kpt_v_invert"];
        if (inv_v.is_boolean()) kpt_v_invert = inv_v.as_bool();
        return true;
    } catch (const std::exception& e) {
        if (err) *err = std::string("解析失败: ") + e.what();
        return false;
    }
}

bool project::load_labels_file(const std::string& path,
                               std::vector<label_def>& out,
                               std::string* err) {
    auto rd = file::read_text(to_fs(path));
    if (!rd.ok()) {
        if (err) *err = rd.error_string();
        return false;
    }
    std::istringstream ss(rd.value());
    std::string line;
    int id = (int)out.size();
    while (std::getline(ss, line)) {
        // 去首尾空白
        size_t b = line.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) continue;
        size_t e = line.find_last_not_of(" \t\r\n");
        std::string name = line.substr(b, e - b + 1);
        if (name.empty() || name[0] == '#') continue;
        label_def l;
        l.id = id++;
        l.name = name;
        l.color = palette_color((int)out.size());
        out.push_back(l);
    }
    return true;
}

// YOLO 导出按数据集划分分目录：images/{train,val,test}/ 与 labels/{train,val,test}/。
// 划分取 image_record::split 真值（空串按 train 缺省），与 CSV / DSWY 共用同一字段。
// 只创建实际有图片落入的 split 子目录，不预建空目录；classes.txt 沿用既有约定放根目录。
bool project::export_yolo(const std::string& out_dir, std::string* err) const {
    fs::path root = to_fs(out_dir);
    std::error_code ec;
    // 先建根目录：classes.txt 写在根，split 子目录随后按实际落入的图片创建。
    fs::create_directories(root, ec);

    // classes.txt：沿用既有约定放根目录，不随 split 分目录。
    {
        std::ostringstream ss;
        for (const auto& l : labels) ss << l.name << "\n";
        auto wr = file::write_text(root / "classes.txt", ss.str());
        if (!wr.ok()) {
            if (err) *err = "写 classes.txt 失败: " + wr.error_string();
            return false;
        }
    }

    int skipped = 0;
    int copy_failed = 0;
    for (const auto& img : images) {
        // 同一 split 约定：空串按 train 缺省；未知值按原样作为子目录名（不新造枚举）。
        const std::string split = img.split.empty() ? "train" : img.split;
        fs::path imgs_dir = root / "images" / to_fs(split);
        fs::path labels_dir = root / "labels" / to_fs(split);
        fs::create_directories(imgs_dir, ec);
        fs::create_directories(labels_dir, ec);

        // 图片落对应 split 子目录：源文件缺失按部分跳过高口径（返回 true + 提示）。
        fs::path src = to_fs(img.file);
        if (!src.is_absolute()) src = to_fs(image_dir) / src;
        fs::path img_dst = imgs_dir / to_fs(img.file).filename();
        if (fs::exists(src)) {
            fs::copy_file(src, img_dst, fs::copy_options::overwrite_existing, ec);
            if (ec) ++copy_failed;
        } else {
            ++copy_failed;
        }

        // 框标注落对应 split 子目录：宽高缺失的旧图跳过其 .txt（沿用既有口径）。
        if (img.boxes.empty()) continue;
        if (img.width <= 0 || img.height <= 0) { ++skipped; continue; }
        std::ostringstream ss;
        for (const auto& b : img.boxes) {
            // 类别索引按 labels 顺序
            int cls = 0;
            for (int i = 0; i < (int)labels.size(); ++i)
                if (labels[i].id == b.label_id) { cls = i; break; }
            double cx = (b.x + b.w / 2.0) / img.width;
            double cy = (b.y + b.h / 2.0) / img.height;
            double nw = b.w / img.width;
            double nh = b.h / img.height;
            char line[128];
            std::snprintf(line, sizeof(line), "%d %.6f %.6f %.6f %.6f\n",
                          cls, cx, cy, nw, nh);
            ss << line;
        }
        fs::path out = labels_dir / (to_fs(file_stem(img.file)).wstring() + L".txt");
        auto wr = file::write_text(out, ss.str());
        if (!wr.ok()) {
            if (err) *err = "写 " + img.file + " 标注失败: " + wr.error_string();
            return false;
        }
    }
    if (err && (skipped > 0 || copy_failed > 0)) {
        std::string note = "提示: ";
        if (skipped > 0)
            note += std::to_string(skipped) + " 张图片缺少尺寸信息标注被跳过（先浏览一遍图片可补齐）";
        if (copy_failed > 0) {
            if (skipped > 0) note += "；";
            note += std::to_string(copy_failed) + " 张图片复制失败（源文件缺失或无权限）";
        }
        *err = note;
    }
    return true;
}

bool project::export_voc(const std::string& out_dir, std::string* err) const {
    fs::path root = to_fs(out_dir);
    fs::path ann_dir = root / "Annotations";
    std::error_code ec;
    fs::create_directories(ann_dir, ec);

    for (const auto& img : images) {
        if (img.boxes.empty()) continue;
        std::ostringstream ss;
        ss << "<annotation>\n";
        ss << "  <folder>" << xml_escape(from_fs(to_fs(image_dir).filename())) << "</folder>\n";
        ss << "  <filename>" << xml_escape(img.file) << "</filename>\n";
        ss << "  <size>\n";
        ss << "    <width>" << img.width << "</width>\n";
        ss << "    <height>" << img.height << "</height>\n";
        ss << "    <depth>3</depth>\n";
        ss << "  </size>\n";
        for (const auto& b : img.boxes) {
            int x1 = (int)std::lround(b.x);
            int y1 = (int)std::lround(b.y);
            int x2 = (int)std::lround(b.x + b.w);
            int y2 = (int)std::lround(b.y + b.h);
            ss << "  <object>\n";
            ss << "    <name>" << xml_escape(label_name(b.label_id)) << "</name>\n";
            ss << "    <pose>Unspecified</pose>\n";
            ss << "    <truncated>0</truncated>\n";
            ss << "    <difficult>0</difficult>\n";
            ss << "    <bndbox>\n";
            ss << "      <xmin>" << x1 << "</xmin>\n";
            ss << "      <ymin>" << y1 << "</ymin>\n";
            ss << "      <xmax>" << x2 << "</xmax>\n";
            ss << "      <ymax>" << y2 << "</ymax>\n";
            ss << "    </bndbox>\n";
            ss << "  </object>\n";
        }
        ss << "</annotation>\n";

        fs::path out = ann_dir / (to_fs(file_stem(img.file)).wstring() + L".xml");
        auto wr = file::write_text(out, ss.str());
        if (!wr.ok()) {
            if (err) *err = "写 " + img.file + " XML 失败: " + wr.error_string();
            return false;
        }
    }
    return true;
}

bool project::export_csv(const std::string& out_file, std::string* err) const {
    std::ostringstream ss;
    // 末列追加 split：逐图写真值（缺省 train），与 DSWY/YOLO 共用 image_record::split 同一字段。
    ss << "filename,label,xmin,ymin,xmax,ymax,width,height,split\n";
    for (const auto& img : images) {
        // 缺省口径：空串按 train 写回，与 DSWY 的 split 回退保持一致。
        const std::string split = img.split.empty() ? "train" : img.split;
        for (const auto& b : img.boxes) {
            int x1 = (int)std::lround(b.x);
            int y1 = (int)std::lround(b.y);
            int x2 = (int)std::lround(b.x + b.w);
            int y2 = (int)std::lround(b.y + b.h);
            ss << img.file << ',' << label_name(b.label_id) << ','
               << x1 << ',' << y1 << ',' << x2 << ',' << y2 << ','
               << img.width << ',' << img.height << ',' << split << '\n';
        }
    }
    auto wr = file::write_text(to_fs(out_file), ss.str());
    if (!wr.ok()) {
        if (err) *err = "写 CSV 失败: " + wr.error_string();
        return false;
    }
    return true;
}

} // namespace anno
