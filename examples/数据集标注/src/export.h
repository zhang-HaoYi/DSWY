#pragma once
// ============================================================================
// @file export.h
// @brief 数据集标注 · 标注导出扩展点
// ----------------------------------------------------------------------------
// 【扩展口】自定义数据集格式接入方式（本期预留，后续按需新增导出器即可）：
//
//   1. 继承 anno::exp::exporter，实现 id()/name()/export_to() 三个纯虚；
//      description()/default_target() 有默认实现，按需覆写。
//   2. 在程序初始化处调用 anno::exp::registry::get().add(...) 注册实例
//      （或向 register_builtin_exporters() 追加一行）。
//   3. 导出对话框按注册表动态生成格式选项，无需改 UI 代码。
//
// 导出器约定：
//   - export_to 的 target 语义由导出器自定义（推荐：目录型格式传输出目录，
//     单文件型格式传输出文件路径）；default_target() 给出默认建议值。
//   - 失败返回 false 并在 err 中写明原因；部分跳过的情况返回 true，
//     把提示写入 err（调用方按提示展示，不视为失败）。
// ============================================================================

#include "annotation.h"

#include <memory>
#include <string>
#include <vector>

namespace anno {
namespace exp {

// ---- 导出器接口（自定义数据集格式实现本接口即可接入）----
class exporter {
public:
    virtual ~exporter() = default;

    // 唯一 id（英文短名，如 "yolo"、"voc"、"csv"、"my_dataset"）
    virtual std::string id() const = 0;

    // 导出对话框中展示的格式名（可中文，建议带一句话说明产出物）
    virtual std::string name() const = 0;

    // 格式补充说明（可选）
    virtual std::string description() const { return {}; }

    // true = target 是目录（调用方引导选择目录）；false = target 是文件
    virtual bool target_is_directory() const { return true; }

    // 默认输出目标建议（基于项目信息生成目录名或文件名，不含根路径）
    virtual std::string default_target(const project& proj) const;

    // 执行导出。target 为输出目录（目录型）或输出文件路径（文件型）
    virtual bool export_to(const project& proj,
                           const std::string& target,
                           std::string* err) = 0;
};

// ---- 导出器注册表 ----
class registry {
public:
    static registry& get();

    // 注册导出器（同 id 覆盖旧的）
    void add(std::unique_ptr<exporter> e);

    // 按注册顺序返回全部导出器（导出对话框按此顺序展示）
    const std::vector<std::unique_ptr<exporter>>& list() const;

    exporter* find(const std::string& id) const;

private:
    registry() = default;
    std::vector<std::unique_ptr<exporter>> exporters_;
};

// 注册内置导出器（YOLO / VOC XML / CSV），程序启动时调用一次。
// 自定义数据集导出器也可以在此函数内追加注册，或独立调用 registry::add。
void register_builtin_exporters();

} // namespace exp
} // namespace anno
