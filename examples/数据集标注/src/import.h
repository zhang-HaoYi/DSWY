#pragma once
// ============================================================================
// @file import.h
// @brief 数据集标注 · 外部数据集导入扩展点
// ----------------------------------------------------------------------------
// 【扩展口】自定义数据集格式接入方式：
//
//   1. 继承 anno::imp::importer，实现 id()/name()/import_from() 三个纯虚；
//      description()/can_import() 有默认实现，按需覆写。
//   2. 在程序初始化处调用 anno::imp::register_builtin_importers() 注册
//      （或向该函数追加一行 registry::get().add(...)）。
//   3. 「打开数据集 / 导入标注」按注册表逐个 can_import() 嗅探格式，
//      命中后调用 import_from() 得到完整项目，无需改 UI 代码。
//
// 导入器约定：
//   - source 为标注文件路径（如 COCO 的 annotations/instances.json）。
//   - import_from 产出完整项目：name、image_dir、labels、images（含标注框）；
//     图片文件按 image_dir + image_record::file 解析（file 可为绝对路径）。
//   - 失败返回 false 并在 err 中写明原因；部分缺失（如个别图片文件未找到）
//     返回 true，把提示写入 err（调用方按提示展示，不视为失败）。
// ============================================================================

#include "annotation.h"

#include <memory>
#include <string>
#include <vector>

namespace anno {
namespace imp {

// ---- 导入器接口（自定义数据集格式实现本接口即可接入）----
class importer {
public:
    virtual ~importer() = default;

    // 唯一 id（英文短名，如 "coco-pose-json"）
    virtual std::string id() const = 0;

    // 「打开数据集」对话框中展示的格式名
    virtual std::string name() const = 0;

    // 格式补充说明（可选）
    virtual std::string description() const { return {}; }

    // 快速嗅探：source 指向的标注文件是否为本格式（读文件头即可，勿做重活）
    virtual bool can_import(const std::string& source) const;

    // 执行导入，产出完整项目。失败返回 false 并写 err
    virtual bool import_from(const std::string& source,
                             project& out,
                             std::string* err) = 0;
};

// ---- 导入器注册表 ----
class registry {
public:
    static registry& get();

    // 注册导入器（同 id 覆盖旧的）
    void add(std::unique_ptr<importer> imp);

    // 按注册顺序返回全部导入器
    const std::vector<std::unique_ptr<importer>>& list() const;

    importer* find(const std::string& id) const;

    // 按注册顺序嗅探，返回首个认领 source 的导入器（无则 nullptr）
    importer* sniff(const std::string& source) const;

private:
    registry() = default;
    std::vector<std::unique_ptr<importer>> importers_;
};

// 注册内置导入器（COCO-Pose JSON），程序启动时调用一次。
// 自定义数据集导入器也可以在此函数内追加注册，或独立调用 registry::add。
void register_builtin_importers();

} // namespace imp
} // namespace anno
