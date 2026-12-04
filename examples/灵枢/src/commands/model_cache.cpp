/**
 * @file model_cache.cpp
 * @brief 模型清单缓存实现（T9 定期增量扫描；互斥锁保护，线程由 role_server 驱动）
 */

#include "commands/model_cache.h"

namespace lingshu {

ModelCache::~ModelCache() = default;

void ModelCache::start(const std::string& models_dir_utf8) {
    std::lock_guard<std::mutex> lock(mutex_);
    models_dir_utf8_ = models_dir_utf8;
    snapshot_ = take_dir_snapshot(models_dir_utf8_);
    scan_installed_models(models_dir_utf8_, models_);
    initialized_ = true;
}

bool ModelCache::refresh() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        return false;
    }
    const std::vector<DirSnapshotEntry> current = take_dir_snapshot(models_dir_utf8_);
    if (snapshots_equal(current, snapshot_)) {
        return false;  // 无变动不重扫（增量语义）
    }
    snapshot_ = current;
    scan_installed_models(models_dir_utf8_, models_);
    return true;
}

std::vector<InstalledModel> ModelCache::list() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) {
        // 兜底：缓存未初始化（如命令直连路径误用）退化为现扫现答
        std::vector<InstalledModel> models;
        scan_installed_models(models_dir_utf8_, models);
        return models;
    }
    return models_;
}

void ModelCache::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    initialized_ = false;
    models_.clear();
    snapshot_.clear();
}

} // namespace lingshu
