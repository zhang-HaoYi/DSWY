/**
 * @file model_cache.h
 * @brief 后端常驻侧的模型清单缓存与定期增量扫描（T9 新增需求）
 *
 * 口径（T9 用户裁定）：--server 常驻期间对 models_dir 定期扫描（内部常量周期），
 * 按「目录快照（路径+mtime/子项计数）」比对，无变动不重扫（增量语义），
 * 有变动才重建模型清单缓存；--list 等命令命中后端时直接读缓存结果。
 * 扫描线程不阻塞 HTTP 处理；退出时干净收线（join，不拦住优雅停机）。
 * 前端直连场景（后端未起）退化为现扫现答（缓存未启动时按需现扫）。
 *
 * 线程安全：缓存读写由互斥锁保护；本类不自启线程（线程属 role_server 侧），
 * start_scan / refresh / shutdown 由持有者按生命周期调用。
 */
#pragma once

#include <mutex>
#include <string>
#include <vector>

#include "commands/model_inventory.h"

namespace lingshu {

/// 模型清单缓存（后端常驻侧；互斥锁保护）
class ModelCache {
public:
    ModelCache() = default;

    ~ModelCache();
    ModelCache(const ModelCache&) = delete;
    ModelCache& operator=(const ModelCache&) = delete;

    /// 设定扫描根目录并立即做首扫（后台快照同步初始化，调用时 HTTP 未在跑）
    void start(const std::string& models_dir_utf8);

    /// 一次增量扫描步：快照比对，无变动跳过重扫，有变动重建清单。返回是否有变动。
    bool refresh();

    /// 读缓存清单（按展示名排序；未初始化时退化为现扫现答，T9 兜底口径）
    std::vector<InstalledModel> list();

    /// 干净收线（占位语义：本类无自有线程，仅保证互斥锁不随析构竞争）
    void shutdown();

private:
    std::mutex mutex_;                        ///< 保护以下全部成员
    std::string models_dir_utf8_;             ///< 扫描根目录（UTF-8）
    bool initialized_ = false;                ///< 是否已做过首扫
    std::vector<DirSnapshotEntry> snapshot_;  ///< 上次快照
    std::vector<InstalledModel> models_;      ///< 上次重建的清单
};

} // namespace lingshu
