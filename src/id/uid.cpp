/**
 * @file uid.cpp
 * @brief UID 管理器实现文件
 * 
 * 实现内容：
 * - UID 管理器单例
 * - UID 创建、获取、释放
 * - 引用计数管理
 * - UID 值复用机制
 * - sk-32 安全随机 token 生成 / 格式校验 / 恒定时间比较
 */

#if defined(_WIN32)
// 精简 windows.h 引入面并禁用 min/max 宏，避免与标准库调用冲突
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "id/uid.hpp"
#include "message/print.hpp"
#include <chrono>
#include <random>

#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#if defined(_MSC_VER)
// BCryptGenRandom 链接依赖：库内自带，避免为 id 模块单独改 CMakeLists
#pragma comment(lib, "bcrypt.lib")
#endif
#endif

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

// ==================== sk-32 安全随机 token 实现 ====================

// 规格自洽断言：总长 = "sk-"（3）+ 随机体位数
static_assert(sk_token_printable_len + 3 == sk_token_total_len, "sk token 规格常量不自洽");

namespace {

// 随机体字符集 0x21-0x7E：共 94 个可打印 ASCII（含大小写与特殊字符，不含空格）
constexpr int kSkCharsetSize = 94;

// 拒绝采样上界 = 94 * 2 = 188：字节 b < 188 时 b % 94 均匀落在 0..93，
// 188..255 舍弃重取，消除取模偏差，保证 94 个字符严格等概率。
constexpr unsigned char kSkRejectFrom = static_cast<unsigned char>(kSkCharsetSize * 2);

/**
 * @brief 取 len 字节密码学安全随机数
 * @return 成功返回 true；全部来源失败返回 false
 *
 * 取舍说明：
 * 1. Windows 首选 BCryptGenRandom（内核 CSPRNG，BCRYPT_USE_SYSTEM_PREFERRED_RNG），
 *    这是平台安全随机源的正统接口，成本与 rand_s 相当；
 * 2. BCryptGenRandom 失败或非 Windows 平台降级 std::random_device：
 *    MSVC 实现取自系统熵源、Linux 实现读 /dev/urandom，实践上具备密码学强度，
 *    但 C++ 标准不保证其为 CSPRNG，故仅作兜底路径。
 */
bool fill_secure_random(unsigned char* buf, std::size_t len) {
#if defined(_WIN32)
    // 平台安全随机源（系统首选 RNG）
    NTSTATUS status = BCryptGenRandom(nullptr, buf, static_cast<ULONG>(len),
                                      BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status == 0) return true;   // STATUS_SUCCESS
    print(MES::_war, "<uid>BCryptGenRandom 失败(status=" + std::to_string(status) + ")，降级 std::random_device");
#endif

    // 兜底：std::random_device。thread_local 避免多线程共享同一实例的实现态。
    try {
        thread_local std::random_device rd;
        for (std::size_t i = 0; i < len; ++i) {
            buf[i] = static_cast<unsigned char>(rd() & 0xFFu);
        }
    } catch (...) {
        return false;
    }
    return true;
}

} // namespace

/**
 * @brief 生成一个 sk-32 安全随机 token
 * @return "sk-" + 32 位 0x21-0x7E 随机字符（总长 35）；熵源不可用返回空串
 *
 * 布局：总长 35 = "sk-"（下标 0..2 固定）+ 下标 3..34 共 32 位随机体。
 * - CSPRNG 取熵，拒绝采样保证 32 位随机体在 94 字符集内均匀取样；
 * - 大小写敏感：原样输出，不做任何归一化；
 * - 唯一性：随机体取值空间 94^32 ≈ 10^63，同一进程内重复概率可忽略，
 *   本函数不做进程内去重（如需绝对唯一，由业务层登记台账比对判定）。
 * - 规格裁定：父裁定 2026-11-24 定案总长 35（原稿「总长 34」为算术笔误，3+32=35）；
 *   历史歧义与回退方式（单常量改 34）见 uid.hpp 注释。
 */
std::string generate_sk_token() {
    std::string token;
    token.reserve(sk_token_total_len);
    token.append("sk-");   // 固定前缀，全小写，大小写敏感

    unsigned char buf[64];
    while (token.size() < sk_token_total_len) {
        if (!fill_secure_random(buf, sizeof(buf))) {
            print(MES::_war, "<uid>安全随机熵源不可用，sk token 生成失败");
            return std::string();   // 空串必然无法通过 is_valid_sk_token
        }
        for (std::size_t i = 0; i < sizeof(buf) && token.size() < sk_token_total_len; ++i) {
            if (buf[i] >= kSkRejectFrom) continue;   // 舍弃取模偏差区
            token.push_back(static_cast<char>(0x21 + buf[i] % kSkCharsetSize));
        }
    }
    return token;
}

/**
 * @brief sk-32 token 纯格式校验
 * @param token 待校验字符串
 * @return 长度 35、前缀 "sk-"、后 32 位（下标 3..34）全部在 0x21-0x7E 时返回 true
 *
 * 仅格式判定，不做台账比对；大小写敏感，前缀必须恰好是 "sk-"。
 */
bool is_valid_sk_token(const std::string& token) {
    if (token.size() != sk_token_total_len) return false;
    if (token[0] != 's' || token[1] != 'k' || token[2] != '-') return false;
    for (std::size_t i = 3; i < token.size(); ++i) {
        // 无符号比较：char 可能有符号，直接比较 0x21 会被负值绕过
        unsigned char c = static_cast<unsigned char>(token[i]);
        if (c < 0x21 || c > 0x7E) return false;
    }
    return true;
}

/**
 * @brief 两个 token 的恒定时间比较（防时序侧信道）
 * @return 长度相等且逐字节全量异或累积为 0 时返回 true
 *
 * - 长度不等直接判否（长度非秘密信息）；
 * - 等长时逐字节异或累积、全程无提前退出，不泄露首个不同字节的位置；
 * - volatile 中转防止编译器把累积过程优化成带早退的等价形式。
 */
bool sk_token_equal(const std::string& lhs, const std::string& rhs) {
    if (lhs.size() != rhs.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        diff |= static_cast<unsigned char>(lhs[i]) ^ static_cast<unsigned char>(rhs[i]);
    }
    volatile unsigned char sink = diff;
    unsigned char result = sink;
    return result == 0;
}

} // namespace uid
