/// @file test_lingshu_inventory.cpp
/// @brief 灵枢模型清单扫描与缓存单元测试（debug::test 框架，T9 两层口径 + 增量扫描）
///
/// 覆盖 T9 质量门的扫描/缓存测试项：
/// - 两层扫描口径：一层目录（自家旧安装）与两层 发布者/模型（LM Studio 同构）都列出，
///   展示名区分（目录名 / 发布者/模型 复合名）
/// - 判定口径：目录内含 .gguf 即一层终态；全是子目录才下探一层；层数防呆最多两层
/// - 模型文件判定：.gguf 大小写不敏感，非模型文件不算
/// - 快照比对纯函数：无变动不重建、有变动重建（mtime / 子项数 / 增删目录任一变化）
/// - level2 盲区修复：快照下探两层目录，level2 内部文件增删触发重建
/// - ModelCache：首扫缓存可读；refresh 无变动不动清单；有变动重建；shutdown 清空
/// - 线程逻辑最小验证：并发 list/refresh 不崩（互斥锁保护口径）
///
/// 全程离线，不依赖网络；临时目录独立，不污染仓库树。

#include <debug/test.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "commands/model_cache.h"
#include "commands/model_inventory.h"
#include "config/path_text.h"

namespace fs = std::filesystem;

namespace {

// 独立临时目录（不污染仓库树）
fs::path make_test_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// 写小文件
void write_bytes(const fs::path& path, const std::string& data) {
    const fs::path parent = path.parent_path();
    std::error_code ec;
    fs::create_directories(parent, ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

// 构造一个含 .gguf 的目录（内容小，只做存在标记）
void make_model_dir(const fs::path& dir) {
    write_bytes(dir / "model.gguf", "gguf-marker");
}

// 展示名列表
std::vector<std::string> names_of(const std::vector<lingshu::InstalledModel>& models) {
    std::vector<std::string> names;
    for (const lingshu::InstalledModel& model : models) {
        names.push_back(model.name);
    }
    return names;
}

// 按名查找
const lingshu::InstalledModel* find_by_name(const std::vector<lingshu::InstalledModel>& models,
                                            const std::string& name) {
    for (const lingshu::InstalledModel& model : models) {
        if (model.name == name) {
            return &model;
        }
    }
    return nullptr;
}

} // namespace

// 模型文件判定：.gguf 大小写不敏感；其他扩展名不命中
DEBUG_TEST(lingshu_inventory, is_model_file_name_case_insensitive) {
    DEBUG_EXPECT_TRUE(lingshu::is_model_file_name("Qwen2.5-0.5B-Instruct-Q8_0.gguf"));
    DEBUG_EXPECT_TRUE(lingshu::is_model_file_name("MODEL.GGUF"));
    DEBUG_EXPECT_TRUE(lingshu::is_model_file_name("a.GgUf"));
    DEBUG_EXPECT_FALSE(lingshu::is_model_file_name("config.json"));
    DEBUG_EXPECT_FALSE(lingshu::is_model_file_name("model.gguf.txt"));
    DEBUG_EXPECT_FALSE(lingshu::is_model_file_name("gguf"));
    DEBUG_EXPECT_FALSE(lingshu::is_model_file_name(""));
}

// 两层扫描：一层终态（自家旧安装）与两层 发布者/模型（LM Studio 同构）都列出
DEBUG_TEST(lingshu_inventory, scan_two_level_layout) {
    const fs::path dir = make_test_dir("lingshu_inventory_scan_test");

    // 一层终态：目录内直接含 .gguf（自家旧单层安装落盘）
    make_model_dir(dir / "Qwen_Qwen2.5-0.5B-Instruct_old_install");

    // 两层：发布者/模型/文件.gguf（LM Studio 实测同构）
    make_model_dir(dir / "lmstudio-community" / "Qwen2.5-0.5B-Instruct-GGUF");
    make_model_dir(dir / "mradermacher" / "translategemma-4b-it-GGUF");

    // 非模型目录：一层空目录、二层无 .gguf 的孙目录，都不列出
    fs::create_directories(dir / "empty_publisher");
    write_bytes(dir / "cturan" / "Olmo-3-7B-Instruct-Q1_0" / "config.json", "{}");

    std::vector<lingshu::InstalledModel> models;
    const std::string root_utf8 = lingshu::to_utf8(dir);
    DEBUG_EXPECT_TRUE(lingshu::scan_installed_models(root_utf8, models));

    const std::vector<std::string> names = names_of(models);
    DEBUG_EXPECT_EQ(models.size(), std::size_t(3));
    DEBUG_EXPECT_TRUE(find_by_name(models, "Qwen_Qwen2.5-0.5B-Instruct_old_install") != nullptr);
    DEBUG_EXPECT_TRUE(find_by_name(models, "lmstudio-community/Qwen2.5-0.5B-Instruct-GGUF") != nullptr);
    DEBUG_EXPECT_TRUE(find_by_name(models, "mradermacher/translategemma-4b-it-GGUF") != nullptr);

    // 形态标注：单层 false / 两层 true
    const lingshu::InstalledModel* one = find_by_name(models, "Qwen_Qwen2.5-0.5B-Instruct_old_install");
    const lingshu::InstalledModel* two = find_by_name(models, "lmstudio-community/Qwen2.5-0.5B-Instruct-GGUF");
    DEBUG_EXPECT_TRUE(one != nullptr && !one->two_level);
    DEBUG_EXPECT_TRUE(two != nullptr && two->two_level);

    // 排序口径：按展示名排序
    DEBUG_EXPECT_TRUE(std::is_sorted(names.begin(), names.end()));
}

// 层数防呆：目录内全是子目录且孙目录还有子目录，只下探两层不递归更深
DEBUG_TEST(lingshu_inventory, scan_depth_capped_at_two) {
    const fs::path dir = make_test_dir("lingshu_inventory_depth_test");

    // 根/a/b/c/model.gguf：c 是第三层，不扫描（b 内无 .gguf，b 的子目录不算）
    write_bytes(dir / "a" / "b" / "c" / "model.gguf", "deep");

    // 根/publisher/model/model.gguf：正好两层，应列出
    make_model_dir(dir / "publisher" / "model");

    std::vector<lingshu::InstalledModel> models;
    DEBUG_EXPECT_TRUE(lingshu::scan_installed_models(lingshu::to_utf8(dir), models));
    DEBUG_EXPECT_EQ(models.size(), std::size_t(1));
    DEBUG_EXPECT_TRUE(find_by_name(models, "publisher/model") != nullptr);
}

// 根目录不存在 = 空清单（不算错），与旧口径一致
DEBUG_TEST(lingshu_inventory, scan_missing_dir_yields_empty) {
    std::vector<lingshu::InstalledModel> models;
    DEBUG_EXPECT_TRUE(lingshu::scan_installed_models(
        lingshu::to_utf8(fs::temp_directory_path() / "lingshu_inventory_missing_dir"), models));
    DEBUG_EXPECT_TRUE(models.empty());
}

// 快照比对纯函数：条目集合与字段完全一致才等价；任一变化判不等
DEBUG_TEST(lingshu_inventory, snapshots_equal_fields) {
    std::vector<lingshu::DirSnapshotEntry> a = {
        {"root", 100, 3},
        {"root/pub", 200, 1},
    };
    std::vector<lingshu::DirSnapshotEntry> same = {
        {"root/pub", 200, 1},
        {"root", 100, 3},   // 顺序不同但内容相同
    };
    DEBUG_EXPECT_TRUE(lingshu::snapshots_equal(a, same));

    // mtime 变化
    std::vector<lingshu::DirSnapshotEntry> mtime_changed = a;
    mtime_changed[0].mtime = 101;
    DEBUG_EXPECT_FALSE(lingshu::snapshots_equal(a, mtime_changed));

    // 子项数变化（新增/删除文件）
    std::vector<lingshu::DirSnapshotEntry> count_changed = a;
    count_changed[1].child_count = 2;
    DEBUG_EXPECT_FALSE(lingshu::snapshots_equal(a, count_changed));

    // 目录增删（条目数变化）
    std::vector<lingshu::DirSnapshotEntry> added = a;
    added.push_back({"root/new_pub", 300, 1});
    DEBUG_EXPECT_FALSE(lingshu::snapshots_equal(a, added));

    std::vector<lingshu::DirSnapshotEntry> removed = a;
    removed.pop_back();
    DEBUG_EXPECT_FALSE(lingshu::snapshots_equal(a, removed));
}

// 实盘快照：增删 .gguf 文件后快照变化；无操作时快照一致
DEBUG_TEST(lingshu_inventory, snapshot_detects_real_changes) {
    const fs::path dir = make_test_dir("lingshu_inventory_snapshot_fs_test");
    make_model_dir(dir / "publisher" / "model");
    const std::string root_utf8 = lingshu::to_utf8(dir);

    const std::vector<lingshu::DirSnapshotEntry> before = lingshu::take_dir_snapshot(root_utf8);

    // 无操作：一致
    const std::vector<lingshu::DirSnapshotEntry> unchanged = lingshu::take_dir_snapshot(root_utf8);
    DEBUG_EXPECT_TRUE(lingshu::snapshots_equal(before, unchanged));

    // 新增模型目录：快照变化
    make_model_dir(dir / "publisher" / "model2");
    const std::vector<lingshu::DirSnapshotEntry> after_add = lingshu::take_dir_snapshot(root_utf8);
    DEBUG_EXPECT_FALSE(lingshu::snapshots_equal(before, after_add));

    // 删除模型目录：快照再变化
    std::error_code ec;
    fs::remove_all(dir / "publisher" / "model2", ec);
    const std::vector<lingshu::DirSnapshotEntry> after_remove = lingshu::take_dir_snapshot(root_utf8);
    DEBUG_EXPECT_TRUE(lingshu::snapshots_equal(before, after_remove));
}

// level2 盲区修复（质量轮挂账项）：level2 模型目录内部文件增删必须触发快照变化，
// 且 ModelCache.refresh 据此重建清单（修复前 level2 内部变动跨多个 30s 周期不可见）
DEBUG_TEST(lingshu_inventory, snapshot_detects_level2_inner_changes) {
    const fs::path dir = make_test_dir("lingshu_inventory_snapshot_level2_test");
    make_model_dir(dir / "publisher" / "model");
    const std::string root_utf8 = lingshu::to_utf8(dir);

    const std::vector<lingshu::DirSnapshotEntry> before = lingshu::take_dir_snapshot(root_utf8);
    // 快照覆盖三层深度：根 + 一层 + 二层（条目数钉住下探口径）
    DEBUG_EXPECT_EQ(before.size(), std::size_t(3));

    // level2 内新增文件（不改 level1 的 mtime/子项数）：快照必须变化
    write_bytes(dir / "publisher" / "model" / "config.json", "{}");
    const std::vector<lingshu::DirSnapshotEntry> after_inner_add =
        lingshu::take_dir_snapshot(root_utf8);
    DEBUG_EXPECT_FALSE(lingshu::snapshots_equal(before, after_inner_add));

    // ModelCache.refresh 据此重建（清单含非模型文件时仍按 .gguf 口径不变）
    lingshu::ModelCache cache;
    cache.start(root_utf8);
    DEBUG_EXPECT_EQ(cache.list().size(), std::size_t(1));
    DEBUG_EXPECT_FALSE(cache.refresh());  // 刚 start 后无新变动

    // 再增删 level2 内文件：refresh 返回 true 且清单重建
    make_model_dir(dir / "publisher" / "model2");
    std::error_code ec;
    fs::remove(dir / "publisher" / "model" / "config.json", ec);
    DEBUG_EXPECT_TRUE(cache.refresh());
    DEBUG_EXPECT_EQ(cache.list().size(), std::size_t(2));
    cache.shutdown();
}

// ModelCache：首扫入缓存；无变动 refresh 不重建；有变动重建；shutdown 清空
DEBUG_TEST(lingshu_inventory, model_cache_refresh_and_invalidate) {
    const fs::path dir = make_test_dir("lingshu_inventory_cache_test");
    make_model_dir(dir / "publisher" / "model");
    const std::string root_utf8 = lingshu::to_utf8(dir);

    lingshu::ModelCache cache;
    cache.start(root_utf8);

    // 首扫缓存可读
    std::vector<lingshu::InstalledModel> models = cache.list();
    DEBUG_EXPECT_EQ(models.size(), std::size_t(1));
    DEBUG_EXPECT_TRUE(find_by_name(models, "publisher/model") != nullptr);

    // 无变动：refresh 返回 false（未重扫），清单不变
    DEBUG_EXPECT_FALSE(cache.refresh());
    models = cache.list();
    DEBUG_EXPECT_EQ(models.size(), std::size_t(1));

    // 有变动：refresh 返回 true，重建后清单包含新模型
    make_model_dir(dir / "publisher" / "model2");
    DEBUG_EXPECT_TRUE(cache.refresh());
    models = cache.list();
    DEBUG_EXPECT_EQ(models.size(), std::size_t(2));
    DEBUG_EXPECT_TRUE(find_by_name(models, "publisher/model2") != nullptr);

    // shutdown 清空；后续 list 退化为现扫现答（目录仍在，清单回到实况）
    cache.shutdown();
    models = cache.list();
    DEBUG_EXPECT_EQ(models.size(), std::size_t(2));
}

// 线程逻辑最小验证：两个线程并发 list/refresh，不崩且结果一致（互斥锁口径）
DEBUG_TEST(lingshu_inventory, model_cache_concurrent_access) {
    const fs::path dir = make_test_dir("lingshu_inventory_cache_thread_test");
    make_model_dir(dir / "pub" / "m1");
    const std::string root_utf8 = lingshu::to_utf8(dir);

    lingshu::ModelCache cache;
    cache.start(root_utf8);

    std::atomic<bool> stop{false};
    std::thread reader([&cache, &stop]() {
        while (!stop.load()) {
            const std::vector<lingshu::InstalledModel> models = cache.list();
            DEBUG_EXPECT_TRUE(models.size() == 1 || models.size() == 2);
        }
    });
    std::thread refresher([&cache, &stop]() {
        while (!stop.load()) {
            cache.refresh();
            std::this_thread::yield();
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    stop.store(true);
    reader.join();
    refresher.join();

    cache.shutdown();
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
