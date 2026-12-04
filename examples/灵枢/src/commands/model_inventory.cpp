/**
 * @file model_inventory.cpp
 * @brief 模型目录扫描与快照增量比对实现（T9 两层扫描口径 + 定期增量扫描）
 *
 * 层数防呆：只扫根一层与其下子目录一层（最多两层），不递归更深。
 * UTF-8 路径纪律：目录迭代走 fs::path 宽路径，展示名经 path_text.h 通道转 UTF-8。
 */

#include "commands/model_inventory.h"

#include <algorithm>
#include <chrono>
#include <system_error>

#include "config/path_text.h"

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// 目录直接子项计数（文件 + 子目录；不可读返回 0）
std::size_t count_children(const fs::path& dir) {
    std::size_t count = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
            break;
        }
        ++count;
    }
    return count;
}

/// 目录 mtime（epoch 秒；取不到为 0）
std::int64_t dir_mtime(const fs::path& dir) {
    std::error_code ec;
    const auto t = fs::last_write_time(dir, ec);
    if (ec) {
        return 0;
    }
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            t.time_since_epoch())
            .count());
}

/// 目录内是否含模型文件（.gguf；只看一层，不递归）
bool dir_has_model_file(const fs::path& dir) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
            break;
        }
        std::error_code type_ec;
        if (!entry.is_regular_file(type_ec) || type_ec) {
            continue;
        }
        if (is_model_file_name(to_utf8(entry.path().filename()))) {
            return true;
        }
    }
    return false;
}

/// 目录内全部文件名（一层，按名排序）
std::vector<std::string> dir_file_names(const fs::path& dir) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
            break;
        }
        std::error_code type_ec;
        if (entry.is_regular_file(type_ec) && !type_ec) {
            names.push_back(to_utf8(entry.path().filename()));
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

/// 目录内全部子目录（一层，路径列表）
std::vector<fs::path> dir_sub_dirs(const fs::path& dir) {
    std::vector<fs::path> dirs;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
            break;
        }
        std::error_code type_ec;
        if (entry.is_directory(type_ec) && !type_ec) {
            dirs.push_back(entry.path());
        }
    }
    std::sort(dirs.begin(), dirs.end());
    return dirs;
}

} // namespace

bool is_model_file_name(const std::string& file_name) {
    static const char k_suffix[] = ".gguf";
    const std::size_t suffix_len = sizeof(k_suffix) - 1;
    if (file_name.size() < suffix_len) {
        return false;
    }
    const std::size_t offset = file_name.size() - suffix_len;
    for (std::size_t i = 0; i < suffix_len; ++i) {
        const char c = file_name[offset + i];
        const char k = k_suffix[i];
        if (c != k && c != (k >= 'a' && k <= 'z' ? static_cast<char>(k - 'a' + 'A') : k)) {
            return false;
        }
    }
    return true;
}

bool scan_installed_models(const std::string& models_dir_utf8,
                           std::vector<InstalledModel>& out) {
    out.clear();
    const fs::path root = path_from_utf8(models_dir_utf8);
    if (root.empty()) {
        return true;
    }
    std::error_code ec;
    if (!fs::is_directory(root, ec) || ec) {
        return true;  // 目录不存在 = 空清单，不算错（与旧口径一致）
    }

    for (const fs::path& level1 : dir_sub_dirs(root)) {
        if (dir_has_model_file(level1)) {
            // 一层终态：自家旧单层安装落盘，直接以目录名列出
            InstalledModel model;
            model.name = to_utf8(level1.filename());
            model.dir_utf8 = to_utf8(level1);
            model.two_level = false;
            out.push_back(std::move(model));
            continue;
        }
        // 目录内无模型文件：按两层形态下探一层（发布者/模型），不再更深
        for (const fs::path& level2 : dir_sub_dirs(level1)) {
            if (!dir_has_model_file(level2)) {
                continue;
            }
            InstalledModel model;
            model.name = to_utf8(level1.filename()) + "/" + to_utf8(level2.filename());
            model.dir_utf8 = to_utf8(level2);
            model.two_level = true;
            out.push_back(std::move(model));
        }
    }

    std::sort(out.begin(), out.end(),
              [](const InstalledModel& a, const InstalledModel& b) {
                  return a.name < b.name;
              });
    return true;
}

std::vector<DirSnapshotEntry> take_dir_snapshot(const std::string& models_dir_utf8) {
    std::vector<DirSnapshotEntry> snapshot;
    const fs::path root = path_from_utf8(models_dir_utf8);
    if (root.empty()) {
        return snapshot;
    }
    std::error_code ec;
    if (!fs::is_directory(root, ec) || ec) {
        return snapshot;  // 目录不存在 = 空快照（重建后仍空则无变动）
    }

    DirSnapshotEntry root_entry;
    root_entry.path_utf8 = models_dir_utf8;
    root_entry.mtime = dir_mtime(root);
    root_entry.child_count = count_children(root);
    snapshot.push_back(std::move(root_entry));

    for (const fs::path& level1 : dir_sub_dirs(root)) {
        DirSnapshotEntry entry;
        entry.path_utf8 = to_utf8(level1);
        entry.mtime = dir_mtime(level1);
        entry.child_count = count_children(level1);
        snapshot.push_back(std::move(entry));
        // level2 下探（修复增量盲区）：level2 模型目录内部文件增删不改 level1
        // mtime/子项数，旧快照两周期不可见；把 level2 一并纳入快照。level2 目录
        // 数量为模型数量级，每次快照多一层 stat 可接受（T9 质量轮裁定）。
        for (const fs::path& level2 : dir_sub_dirs(level1)) {
            DirSnapshotEntry deep;
            deep.path_utf8 = to_utf8(level2);
            deep.mtime = dir_mtime(level2);
            deep.child_count = count_children(level2);
            snapshot.push_back(std::move(deep));
        }
    }
    return snapshot;
}

bool snapshots_equal(const std::vector<DirSnapshotEntry>& a,
                     const std::vector<DirSnapshotEntry>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    const auto by_path = [](const DirSnapshotEntry& x, const DirSnapshotEntry& y) {
        return x.path_utf8 < y.path_utf8;
    };
    std::vector<DirSnapshotEntry> left = a;
    std::vector<DirSnapshotEntry> right = b;
    std::sort(left.begin(), left.end(), by_path);
    std::sort(right.begin(), right.end(), by_path);
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (left[i].path_utf8 != right[i].path_utf8 || left[i].mtime != right[i].mtime ||
            left[i].child_count != right[i].child_count) {
            return false;
        }
    }
    return true;
}

} // namespace lingshu
