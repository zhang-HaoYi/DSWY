/**
 * @file uid.cpp
 * @brief UID 管理器实现文件
 * 
 * 实现内容：
 * - UID 管理器单例
 * - UID 创建、获取、释放
 * - 引用计数管理
 * - UID 值复用机制
 */

#include "id/uid.hpp"
#include "message/print.hpp"
#include <chrono>

namespace uid {

/**
 * @brief 获取 UID 管理器单例实例
 * @return UID 管理器引用
 * 
 * 使用静态局部变量实现线程安全的单例模式
 */
uid_manager& uid_manager::getInstance() {
    static uid_manager instance;
    return instance;
}

/**
 * @brief 获取或创建 UID
 * @param uuid 业务唯一标识符
 * @return UID 基础结构指针
 * 
 * 流程：
 * 1. 查找现有 UUID，若存在则增加引用计数
 * 2. 若不存在则创建新 UID
 * 3. 优先复用已释放的 UID 值
 */
uid_basic* uid_manager::get_uid(std::string uuid) {
    std::lock_guard<std::mutex> lock(mtx);
    
    // 查找现有 UUID
    auto it = uids.find(uuid);
    if (it != uids.end()) {
        // 复用现有 UID，增加引用计数
        uid_basic* uid = it->second;
        uid->num++;
        print(MES::_log, "<uid_manager>复用UID: uid=" + std::to_string(uid->uid) + " uuid=" + uuid + " 引用:" + std::to_string(uid->num));
        return uid;
    }
    
    // 创建新 UID
    uid_basic* new_uid = new uid_basic();
    
    // 优先复用已释放的 UID 值
    if (!free_uids.empty()) {
        new_uid->uid = *free_uids.begin();
        free_uids.erase(free_uids.begin());
    } else {
        // 无空闲 UID 时分配新值
        new_uid->uid = quantity++;
    }
    
    new_uid->uuid = std::move(uuid);
    new_uid->num = 1;
    uids[new_uid->uuid] = new_uid;
    
    print(MES::_log, "<uid_manager>新建UID: uid=" + std::to_string(new_uid->uid) + " uuid=" + new_uid->uuid + " 引用:" + std::to_string(new_uid->num));
    return new_uid;
}

/**
 * @brief 释放 UID 引用
 * @param uid 要释放的 UID 指针
 * 
 * 流程：
 * 1. 减少引用计数
 * 2. 引用计数为 0 时回收资源
 * 3. 将 UID 值加入空闲列表供复用
 */
void uid_manager::delete_uid(uid_basic* uid) {
    std::lock_guard<std::mutex> lock(mtx);
    
    // 检查管理器是否已销毁
    if (!running) {
        print(MES::_war, "<uid_manager>UID管理器已回收，uid早已释放");
        return;
    }
    
    // 减少引用计数
    uid->num--;
    print(MES::_log, "<uid_manager>UID引用减少: uid=" + std::to_string(uid->uid) + " uuid=" + uid->uuid + " 剩余=" + std::to_string(uid->num));
    
    // 引用计数为 0 时回收
    if (uid->num == 0) {
        print(MES::_log, "<uid_manager>回收UID: uid=" + std::to_string(uid->uid) + " uuid=" + uid->uuid);
        
        // 将 UID 值加入空闲列表
        free_uids.insert(uid->uid);
        
        // 从映射表中移除
        uids.erase(uid->uuid);
        delete uid;
    }
}

/**
 * @brief UID 管理器析构函数
 * 
 * 清理所有 UID 资源
 */
uid_manager::~uid_manager() {
    for (auto& pair : uids) {
        delete pair.second;
    }
    uids.clear();
    running = false;
    print(MES::_inf, "<uid_manager> 析构");
}

// ==================== UID 类实现 ====================

/**
 * @brief 通过 UUID 构造 UID
 */
UID::UID(std::string uuid) : basic_uid(uid_manager::getInstance().get_uid(std::move(uuid))) {}

/**
 * @brief 复制构造函数
 * 
 * 自动增加引用计数
 */
UID::UID(const UID& other) : basic_uid(uid_manager::getInstance().get_uid(other.basic_uid->uuid)) {}

/**
 * @brief 默认构造函数
 * 
 * 使用特殊 UUID "empty"
 */
UID::UID() : basic_uid(uid_manager::getInstance().get_uid("empty")) {}

/**
 * @brief 析构函数
 * 
 * 自动释放引用
 */
UID::~UID() {
    if (basic_uid) {
        uid_manager::getInstance().delete_uid(basic_uid);
        basic_uid = nullptr;
    }
}

/**
 * @brief 自动生成新的 UUID
 * 
 * 使用当前时间戳作为 UUID
 */
void UID::generate() {
    if (basic_uid) uid_manager::getInstance().delete_uid(basic_uid);
    
    // 使用当前系统时间作为 UUID
    std::string uuid = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    basic_uid = uid_manager::getInstance().get_uid(std::move(uuid));
}

/**
 * @brief 设置新的 UUID
 * @param uuid 新的业务唯一标识符
 */
void UID::set(std::string uuid) {
    if (basic_uid) uid_manager::getInstance().delete_uid(basic_uid);
    basic_uid = uid_manager::getInstance().get_uid(std::move(uuid));
}

/**
 * @brief 获取内部 UID 值
 * @return UID 数值，无效时返回 -1
 */
long long UID::get_uid() const {
    if (basic_uid) return basic_uid->uid;
    return -1;
}

/**
 * @brief 获取业务 UUID
 * @return UUID 字符串，无效时返回 "empty"
 */
std::string UID::get_uuid() const {
    if (basic_uid) return basic_uid->uuid;
    return "empty";
}

/**
 * @brief 转换为字符串表示
 * @return 格式: "uid:<数值> uuid:<字符串>"
 */
std::string UID::to_string() const {
    if (basic_uid) return "uid:" + std::to_string(basic_uid->uid) + " uuid:" + basic_uid->uuid;
    return "empty";
}

/**
 * @brief UID 相等比较
 */
bool UID::operator==(const UID& other) const {
    if (!basic_uid || !other.basic_uid) return false;
    return basic_uid->uid == other.basic_uid->uid;
}

/**
 * @brief UID 小于比较（按 UUID 字符串）
 */
bool UID::operator<(const UID& other) const {
    if (!basic_uid || !other.basic_uid) return false;
    return basic_uid->uuid < other.basic_uid->uuid;
}

/**
 * @brief 与字符串比较
 */
bool UID::operator==(const std::string& str) const {
    if (!basic_uid) return false;
    return basic_uid->uuid == str;
}

/**
 * @brief 字符串赋值
 */
void UID::operator=(const std::string uuid) {
    if (basic_uid) uid_manager::getInstance().delete_uid(basic_uid);
    basic_uid = uid_manager::getInstance().get_uid(std::move(uuid));
}

/**
 * @brief UID 赋值
 */
void UID::operator=(const UID& other) {
    if (basic_uid) uid_manager::getInstance().delete_uid(basic_uid);
    basic_uid = uid_manager::getInstance().get_uid(other.basic_uid->uuid);
}

/**
 * @brief 流输出操作符
 */
std::ostream& operator<<(std::ostream& os, const UID& uid) {
    os << "uid:" << uid.basic_uid->uid << " uuid:" << uid.basic_uid->uuid;
    return os;
}

} // namespace uid
