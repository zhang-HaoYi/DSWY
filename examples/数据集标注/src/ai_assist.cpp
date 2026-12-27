// ============================================================================
// @file ai_assist.cpp
// @brief 数据集标注 · 模型辅助（双目录模型发现 + v3 执行器推理）实现
// ============================================================================

#include "ai_assist.h"
#include "paths.h"

#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/letterbox.h"
#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/postprocess_config.h"
#include "AI/neural_network/v3/run/raw_merge.h"
#include "thread/pool.hpp"

#include <stb_image.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace ui_anno {

namespace fs = std::filesystem;
namespace v3 = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace v3pp = AI::neural_network::v3::run::processors;
namespace data = AI::neural_network::data;

namespace {

bool read_file_bytes(const fs::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

std::string lower_ext(const fs::path& p) {
    std::string ext = anno::paths::from_fs(p.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return ext;
}

// 解析模型目录内实际 ONNX：<name>_best.onnx > <name>.onnx > <name>_final.onnx，
// 均缺失时回退目录内任意 .onnx（字典序首个）。
std::string pick_onnx(const fs::path& model_dir, const std::string& name) {
    std::error_code ec;
    const char* suffixes[] = {"_best", "", "_final"};
    for (const char* suffix : suffixes) {
        fs::path p = model_dir / anno::paths::to_fs(name + suffix + ".onnx");
        if (fs::is_regular_file(p, ec)) return anno::paths::from_fs(p);
    }
    std::vector<std::string> fallback;
    for (fs::directory_iterator it(model_dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (!it->is_regular_file(fec)) continue;
        if (lower_ext(it->path()) == ".onnx") fallback.push_back(anno::paths::from_fs(it->path()));
    }
    std::sort(fallback.begin(), fallback.end());
    return fallback.empty() ? std::string() : fallback.front();
}

struct parsed_class_table {
    std::vector<std::string> names;
    std::vector<bool> protected_flags;
};

parsed_class_table load_class_table(const fs::path& model_dir) {
    parsed_class_table out;
    std::string content;
    if (!read_file_bytes(model_dir / "class_name.txt", content)) return out;

    auto parsed = AI::neural_network::parse_class_entries(content);
    if (parsed.ok()) {
        const auto& entries = parsed.value().entries;
        for (const auto& e : entries) {
            out.names.push_back(e.name);
            out.protected_flags.push_back(e.protected_flag);
        }
        return out;
    }
    // 扩展格式非法时退回旧纯类名口径（每行一个类名，去行尾 CR）
    size_t pos = 0;
    while (pos <= content.size()) {
        size_t nl = content.find('\n', pos);
        std::string line = content.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
            out.names.push_back(line);
            out.protected_flags.push_back(false);
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return out;
}

} // namespace

std::vector<std::string> assist_model_base_dirs() {
    fs::path exe_dir = anno::paths::to_fs(anno::paths::exe_dir());
    fs::path local = exe_dir / "res" / "models";
    fs::path sibling = (exe_dir / ".." / "model" / "res" / "models").lexically_normal();
    return {anno::paths::from_fs(local), anno::paths::from_fs(sibling)};
}

std::vector<assist_model_entry> list_assist_models() {
    std::vector<assist_model_entry> out;
    const auto base_dirs = assist_model_base_dirs();
    for (size_t di = 0; di < base_dirs.size(); ++di) {
        const std::string& base = base_dirs[di];
        std::error_code ec;
        fs::path base_fs = anno::paths::to_fs(base);
        if (!fs::is_directory(base_fs, ec)) continue;

        std::vector<assist_model_entry> found;
        for (fs::directory_iterator it(base_fs, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code sec;
            if (!it->is_directory(sec)) continue;
            std::string name = anno::paths::from_fs(it->path().filename());
            if (name.empty() || name[0] == '.') continue;
            std::string onnx = pick_onnx(it->path(), name);
            if (onnx.empty()) continue;

            assist_model_entry e;
            e.name = name;
            e.base_dir = base;
            e.model_dir = anno::paths::from_fs(it->path());
            e.onnx_path = onnx;
            e.source_label = (di == 0) ? "程序目录/res/models" : "../model/res/models";
            std::error_code fec;
            e.file_size = static_cast<std::size_t>(fs::file_size(anno::paths::to_fs(onnx), fec));
            found.push_back(std::move(e));
        }
        std::sort(found.begin(), found.end(),
                  [](const assist_model_entry& a, const assist_model_entry& b) {
                      return a.name < b.name;
                  });
        for (auto& e : found) {
            // 同名模型优先程序目录（先扫描），避免列表重复
            bool dup = false;
            for (const auto& existing : out) {
                if (existing.name == e.name) { dup = true; break; }
            }
            if (!dup) out.push_back(std::move(e));
        }
    }
    return out;
}

struct assist_model::impl {
    // plan 必须比 session 长寿：声明在前，析构逆序保证先销毁 session
    v3::ExecPlan plan;
    std::unique_ptr<v3run::Session> session;
    std::vector<std::string> class_names;
    std::vector<bool> protected_flags;
    std::vector<size_t> in_shape{1, 3, 640, 640};
    std::string model_name;
};

assist_model::assist_model() : impl_(std::make_unique<impl>()) {}
assist_model::~assist_model() = default;

void assist_model::unload() {
    impl_->session.reset();
    impl_->plan = v3::ExecPlan{};
    impl_->class_names.clear();
    impl_->protected_flags.clear();
    impl_->in_shape = {1, 3, 640, 640};
    impl_->model_name.clear();
}

bool assist_model::loaded() const { return impl_->session != nullptr; }
const std::string& assist_model::model_name() const { return impl_->model_name; }

bool assist_model::load(const assist_model_entry& entry, std::string* err) {
    auto fail = [&](const std::string& msg) {
        if (err) *err = msg;
        unload();
        return false;
    };
    unload();

    fs::path onnx_fs = anno::paths::to_fs(entry.onnx_path);
    if (entry.onnx_path.empty() || !fs::is_regular_file(onnx_fs)) {
        return fail("模型 ONNX 文件不存在: " + entry.onnx_path);
    }

    // v3 执行器复用 runtime 线程池；首次使用前初始化
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) pool.init();

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    v3r::ensure_builtin_fusion_rules(reg);
    v3pp::ensure_builtin_processors(reg);

    v3f::FrontendDiagnostics diag;
    auto fr_r = v3f::lower_onnx_file(onnx_fs, &reg, &diag);
    if (!fr_r.ok()) {
        std::string msg = "ONNX 解析失败: " + fr_r.message();
        if (!diag.unrecognized.empty()) {
            msg += "（未识别节点: " + diag.unrecognized.front().name + " / " +
                   diag.unrecognized.front().op_type + "）";
        }
        return fail(msg);
    }
    v3f::FrontendResult fr = std::move(fr_r).value();

    v3c::CompileOptions copts;
    copts.thread_budget = 0;
    auto plan_r = v3c::compile(fr.ir, reg, copts);
    if (!plan_r.ok()) return fail("模型编译失败: " + plan_r.message());
    impl_->plan = std::move(plan_r).value();

    if (fr.weights.nodes.empty()) return fail("模型缺少权重包");
    auto bind_r = v3f::bind_frontend_weights(impl_->plan, fr.weights, &reg);
    if (!bind_r.ok()) return fail("权重回填失败: " + bind_r.message());

    // 输入形状取计划图输入 value 的静态形状（缺省 640×640）
    impl_->in_shape = {1, 3, 640, 640};
    if (!impl_->plan.input_values.empty()) {
        const v3::Value* vin = nullptr;
        for (const auto& v : impl_->plan.values) {
            if (v.name == impl_->plan.input_values.front()) {
                vin = &v;
                break;
            }
        }
        if (vin && vin->shape.size() == 4 && vin->shape[1] > 0 && vin->shape[2] > 0 &&
            vin->shape[3] > 0) {
            impl_->in_shape = {
                vin->shape[0] > 0 ? static_cast<size_t>(vin->shape[0]) : static_cast<size_t>(1),
                static_cast<size_t>(vin->shape[1]),
                static_cast<size_t>(vin->shape[2]),
                static_cast<size_t>(vin->shape[3])};
        }
    }
    if (impl_->in_shape[1] != 3 || impl_->in_shape[2] != impl_->in_shape[3]) {
        return fail("暂不支持非 3 通道或非正方形输入的模型");
    }

    v3run::SessionOptions sopts;
    sopts.max_inflight = 1;
    sopts.policy = v3run::DeliveryPolicy::latest;
    sopts.inline_intraop = true;
    impl_->session = std::make_unique<v3run::Session>(impl_->plan, sopts);
    if (!impl_->session->valid()) {
        std::string msg = "推理会话创建失败: " + impl_->session->error();
        return fail(msg);
    }

    parsed_class_table table = load_class_table(anno::paths::to_fs(entry.model_dir));
    impl_->class_names = std::move(table.names);
    impl_->protected_flags = std::move(table.protected_flags);
    impl_->model_name = entry.name;
    return true;
}

bool assist_model::infer_rgba(const unsigned char* rgba, int width, int height,
                              std::vector<anno::assist_box>& out, std::string* err) {
    auto fail = [&](const std::string& msg) {
        if (err) *err = msg;
        return false;
    };
    if (!impl_->session) return fail("尚未加载模型");
    if (!rgba || width <= 0 || height <= 0) return fail("图像像素无效");

    const size_t pixel_count = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::vector<unsigned char> bgr(pixel_count * 3);
    for (size_t i = 0; i < pixel_count; ++i) {
        bgr[i * 3 + 0] = rgba[i * 4 + 2];
        bgr[i * 3 + 1] = rgba[i * 4 + 1];
        bgr[i * 3 + 2] = rgba[i * 4 + 0];
    }

    data::letterbox_meta meta{};
    auto px = data::letterbox_bgr_to_nchw(bgr.data(), width, height,
                                          impl_->in_shape[2], meta);
    if (!px.ok()) return fail("letterbox 预处理失败: " + px.message());

    AI::neural_network::Tensor input(impl_->in_shape, px.value());
    auto out_r = impl_->session->run_frame({input});
    if (!out_r.ok()) return fail("推理执行失败: " + out_r.message());
    const auto& outputs = out_r.value();
    if (outputs.empty()) return fail("模型没有输出张量");

    // 只解码检测框：多输出（如 pose det+kpt）时取 2D 检测拼接张量，kpt 分支不用
    const AI::neural_network::Tensor* det = &outputs[0];
    if (outputs.size() >= 2) {
        for (const auto& t : outputs) {
            if (t.shape().size() == 2) {
                det = &t;
                break;
            }
        }
    }

    auto merged_r = v3run::merge_det_kpt(impl_->plan, *det, nullptr, meta,
                                         static_cast<std::int64_t>(impl_->in_shape[2]),
                                         static_cast<std::int64_t>(impl_->in_shape[3]));
    if (!merged_r.ok()) return fail("模型输出合并失败: " + merged_r.message());
    const auto& merged = merged_r.value();

    std::vector<std::string> names = impl_->class_names;
    if (names.size() != static_cast<size_t>(merged.nc)) names.clear();
    v3::HeadSpec spec;
    spec.kind = "det";
    spec.num_classes = merged.nc;
    spec.reg_max = merged.reg_max;
    spec.class_species.assign(static_cast<size_t>(merged.nc), -1);
    auto head_r = v3pp::make_head_binding(spec, names);
    if (!head_r.ok()) return fail("后处理绑定失败: " + head_r.message());

    v3pp::PostprocessConfig cfg = v3pp::default_postprocess_config();
    auto dets = v3pp::decode_detections(merged.raw, head_r.value(), cfg.nms);

    out.clear();
    out.reserve(dets.size());
    for (const auto& d : dets) {
        const double x1 = d.bbox[0];
        const double y1 = d.bbox[1];
        const double x2 = d.bbox[2];
        const double y2 = d.bbox[3];
        if (x2 <= x1 || y2 <= y1) continue;
        anno::assist_box b;
        b.class_id = static_cast<int>(d.class_id);
        if (b.class_id >= 0 && static_cast<size_t>(b.class_id) < names.size()) {
            b.class_name = names[static_cast<size_t>(b.class_id)];
        } else {
            b.class_name = "cls" + std::to_string(b.class_id);
        }
        if (b.class_id >= 0 && static_cast<size_t>(b.class_id) < impl_->protected_flags.size()) {
            b.protected_flag = impl_->protected_flags[static_cast<size_t>(b.class_id)];
        }
        b.x = x1;
        b.y = y1;
        b.w = x2 - x1;
        b.h = y2 - y1;
        out.push_back(std::move(b));
    }
    return true;
}

bool assist_model::infer_image(const std::string& path_utf8, std::vector<anno::assist_box>& out,
                               std::string* err) {
    auto fail = [&](const std::string& msg) {
        if (err) *err = msg;
        return false;
    };
    if (!impl_->session) return fail("尚未加载模型");

    std::string bytes;
    if (!read_file_bytes(anno::paths::to_fs(path_utf8), bytes) || bytes.empty()) {
        return fail("图片读取失败: " + path_utf8);
    }
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load_from_memory(
        reinterpret_cast<const unsigned char*>(bytes.data()),
        static_cast<int>(bytes.size()), &w, &h, &channels, 4);
    if (!pixels) {
        const char* reason = stbi_failure_reason();
        return fail(std::string("图片解码失败: ") + (reason ? reason : "unknown"));
    }
    bool ok = infer_rgba(pixels, w, h, out, err);
    stbi_image_free(pixels);
    return ok;
}

} // namespace ui_anno
