#pragma once
// ============================================================================
// @file ai_assist.h
// @brief 数据集标注 · 模型辅助（模型发现 + V3 执行器 CPU 推理）
// ----------------------------------------------------------------------------
// 模型目录（两条逻辑都检索）：
//   1) 程序所在位置（file 模块）/res/models/
//   2) ../model/res/models（如 build/bin/Release/model/res/models）
// 推理承接：AI 模块 neural_network 分支 v3 执行器（ONNX → IR → ExecPlan → Session），
// 仅解码检测框（pose 模型也只取框），输出原图像素坐标。
// ============================================================================

#include "assist_apply.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace ui_anno {

// 一个可加载模型（模型子目录 + 实际 ONNX 文件）
struct assist_model_entry {
    std::string name;          // 模型目录名
    std::string base_dir;      // 模型根目录（UTF-8）
    std::string model_dir;     // 模型子目录（UTF-8）
    std::string onnx_path;     // 实际 ONNX 文件（UTF-8）
    std::string source_label;  // 来源标注：程序目录/res/models 或 ../model/res/models
    std::size_t file_size = 0;
};

// 两个候选模型根目录（UTF-8，路径已规范化）
std::vector<std::string> assist_model_base_dirs();

// 扫描两个根目录下的模型（同名模型优先取程序目录；按目录名排序）
std::vector<assist_model_entry> list_assist_models();

class assist_model {
public:
    assist_model();
    ~assist_model();
    assist_model(const assist_model&) = delete;
    assist_model& operator=(const assist_model&) = delete;

    // 加载模型（ONNX lowering + 编译 + 权重回填 + 类别表）；失败写 err
    bool load(const assist_model_entry& entry, std::string* err = nullptr);
    void unload();
    bool loaded() const;
    const std::string& model_name() const;

    // RGBA8 像素推理（视频帧直接走这里）
    bool infer_rgba(const unsigned char* rgba, int width, int height,
                    std::vector<anno::assist_box>& out, std::string* err = nullptr);
    // 解码图片文件为 RGBA 后推理（UTF-8 路径，宽字符读盘避免中文路径失败）
    bool infer_image(const std::string& path_utf8, std::vector<anno::assist_box>& out,
                     std::string* err = nullptr);

private:
    struct impl;
    std::unique_ptr<impl> impl_;
};

} // namespace ui_anno
