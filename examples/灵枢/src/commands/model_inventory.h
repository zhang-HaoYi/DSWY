/**
 * @file model_inventory.h
 * @brief 模型目录扫描与快照增量比对（T9 裁定的两层扫描口径与定期增量扫描）
 *
 * 扫描口径（T9，LM Studio / 魔搭同构全口径兼容）：
 *   - 一层目录（灵枢旧单层安装落盘）：目录内含 .gguf 等模型文件即视为一个模型，
 *     以目录名直接列出；
 *   - 两层目录（LM Studio 实测 发布者/模型/文件.gguf）：目录内全是子目录时下探一层，
 *     各子目录内含 .gguf 等模型文件即视为一个模型，以 发布者/模型 复合名列出；
 *   - 层数防呆：最多下探两层，不递归更深，防循环扫描。
 * 判定模型文件：扩展名 .gguf（大小写不敏感）；含模型文件的目录即模型终态。
 *
 * 快照增量比对（T9 定期扫描）：目录快照为 路径 + mtime + 子项计数 的向量；
 * 覆盖根、一层子目录与两层目录（level2 模型目录，修复 level2 内部文件增删
 * 跨周期不可见的增量盲区）；无变动不重建模型清单缓存，有变动才重扫。
 * 快照与清单均为纯值结构，比对与扫描拆成纯函数供单测直接覆盖。
 *
 * C10：本头不包含 parser/json 头；JSON 组装在 command_router 侧完成。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace lingshu {

/// 一个已安装模型的扫描结果条目
struct InstalledModel {
    std::string name;        ///< 展示名：自家单层为目录名，两层为 发布者/模型 复合名
    std::string dir_utf8;    ///< 模型目录（UTF-8 绝对路径）
    bool two_level = false;  ///< 是否为两层形态（发布者/模型）
};

/// 目录快照条目（路径 + mtime + 子项计数，增量比对的依据）
struct DirSnapshotEntry {
    std::string path_utf8;   ///< 目录路径（UTF-8）
    std::int64_t mtime = 0;  ///< 最后写入时间（epoch 秒；取不到为 0）
    std::size_t child_count = 0;  ///< 直接子项数（文件 + 子目录）
};

/**
 * @brief 判断文件是否按模型文件口径命中（扩展名 .gguf，大小写不敏感）
 */
bool is_model_file_name(const std::string& file_name);

/**
 * @brief 扫描模型根目录，产出已安装模型清单（纯只读，不写文件系统）
 *
 * 两层口径：根下目录含 .gguf 文件即一层终态模型；全是子目录则下探一层，
 * 各子目录含 .gguf 文件即模型（发布者/模型 复合名）。最多两层，防循环。
 * @param models_dir_utf8 模型根目录（UTF-8）；不存在或不可读产出空清单
 * @param out 清单（按展示名排序）
 * @return 是否成功完成扫描（目录不存在视为成功 + 空清单）
 */
bool scan_installed_models(const std::string& models_dir_utf8, std::vector<InstalledModel>& out);

/**
 * @brief 对根目录、一层与两层子目录取快照（路径 + mtime + 子项计数）
 *
 * 快照覆盖扫描关心的全部三层深度（根 + 一层 + 二层）：level2 模型目录的
 * 内部文件增删也触发快照变化（修复增量盲区）。层数与 scan_installed_models
 * 的层数防呆同口径。
 * @param models_dir_utf8 模型根目录（UTF-8）；不存在时产出空快照
 */
std::vector<DirSnapshotEntry> take_dir_snapshot(const std::string& models_dir_utf8);

/**
 * @brief 快照比对纯函数：两份快照是否等价（条目集合与各字段完全一致）
 *
 * 顺序不敏感（按路径比较）；无变动即 false，调用方据此跳过重扫（增量语义）。
 */
bool snapshots_equal(const std::vector<DirSnapshotEntry>& a,
                     const std::vector<DirSnapshotEntry>& b);

} // namespace lingshu
