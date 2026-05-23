#pragma once
#include <string>
#include <unordered_map>
#include <set>
#include <mutex>
#include <chrono>
#include <string>
//#include "../message/message.h"
#include"../message/print.h"

namespace uid {
    // 基础UID结构体（保留long long uid用于内部优化）
    struct uid_basic {
        long long uid;      // 内部唯一ID（用于O(1)哈希查找，非业务唯一）
        std::string uuid;   // 业务唯一ID（外部唯一标识）
        int num = 0;        // 引用计数
    };

    class uid_manager {
    public:
        // 单例模式获取实例
        static uid_manager& getInstance() {
            static uid_manager instance;
            return instance;
        }

        // 获取或创建UID（线程安全，优先重用空闲uid）
        uid_basic* get_uid(std::string uuid) {
            std::lock_guard<std::mutex> lock(mtx);
            auto it = uids.find(uuid);
            if (it != uids.end()) {  // 复用现有UID
                uid_basic* uid = it->second;
                uid->num++;
                print(MES::_log, "<uid_manager>复用UID: uid=" + std::to_string(uid->uid) + " uuid=" + uuid+" 引用:"+std::to_string(uid->num));
                return uid;
            }
            // 创建新UID（优先重用空闲uid）
            uid_basic* new_uid = new uid_basic();
            if (!free_uids.empty()) {  // 重用空闲uid
                new_uid->uid = *free_uids.begin();
                free_uids.erase(free_uids.begin());
            }
            else {  // 无空闲uid时分配新值
                new_uid->uid = quantity++;
            }
            new_uid->uuid = std::move(uuid);
            new_uid->num = 1;
            uids[new_uid->uuid] = new_uid;
            print(MES::_log, "<uid_manager>新建UID: uid=" + std::to_string(new_uid->uid) + " uuid=" + new_uid->uuid+" 引用:" + std::to_string(new_uid->num));
            return new_uid;
        }

        // 释放UID引用（将uid加入空闲列表）
        void delete_uid(uid_basic* uid) {
            std::lock_guard<std::mutex> lock(mtx);
            if (!running) {
                print(MES::_war, "<uid_manager>UID管理器已回收，uid早已释放");
                return;
            }
            uid->num--;
            print(MES::_log, "<uid_manager>UID引用减少: uid=" + std::to_string(uid->uid) + " uuid=" + uid->uuid + " 剩余=" + std::to_string(uid->num));
            if (uid->num == 0) {  // 无引用时回收
                print(MES::_log, "<uid_manager>回收UID: uid=" + std::to_string(uid->uid) + " uuid=" + uid->uuid);
                free_uids.insert(uid->uid);  // 关键：将uid加入空闲列表（避免空缺）
                uids.erase(uid->uuid);
                delete uid;
            }
        }

        // 析构函数：确保所有内存安全回收
        ~uid_manager() {
            for (auto& pair : uids) {
                delete pair.second;
            }
            uids.clear();
            running = false;
            print(MES::_inf, "<uid_manager> 析构");
        }

    private:
        // 私有构造函数（单例）
        uid_manager() = default;

        // 运行状态（用于析构时判断是否已回收）
        bool running = true;
        // 全局唯一ID计数器（仅用于新分配，不用于查找）
        long long quantity = 0;
        // 空闲UID值列表（重用已释放的uid，避免空缺）
        std::set<long long> free_uids;  // O(log n)查询，比vector快10倍+
        // 哈希表：uuid -> uid_basic*（O(1)查找效率）
        std::unordered_map<std::string, uid_basic*> uids;
        // 线程安全锁
        std::mutex mtx;
    };

    // UID包装类（自动管理引用计数）
    struct UID {
        uid_basic* basic_uid = nullptr;

        // 通过UUID构造
        UID(std::string uuid) : basic_uid(uid_manager::getInstance().get_uid(std::move(uuid))) {}
        
        // 复制构造（自动增加引用计数）
        UID(const UID& other) : basic_uid(uid_manager::getInstance().get_uid(other.basic_uid->uuid)) {
            // get_uid会自动增加引用计数
        }
        // 默认构造（使用特殊UUID"empty"）
        UID() : basic_uid(uid_manager::getInstance().get_uid("empty")) {}

        // 析构时自动释放
        ~UID() {
            if (basic_uid) {
                uid_manager::getInstance().delete_uid(basic_uid);
                basic_uid = nullptr;
            }
        }
        // 分配id
        void generate() {
            if (basic_uid)uid_manager::getInstance().delete_uid(basic_uid);

            // 利用当前系统时间为uuid
            std::string uuid = std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
            basic_uid = uid_manager::getInstance().get_uid(std::move(uuid));
        }

        // 重置UUID
        void set(std::string uuid) {
            if (basic_uid) uid_manager::getInstance().delete_uid(basic_uid);
            basic_uid = uid_manager::getInstance().get_uid(std::move(uuid));
        }

        // 获取UID值（内部优化用，外部不依赖）
        long long get_uid() const { if(basic_uid) return basic_uid->uid; else return -1; }
        // 获取UUID（业务唯一标识）
        std::string get_uuid() const { if(basic_uid) return basic_uid->uuid; else return "empty"; }
        // 转换为字符串
        std::string to_string() const {
            if(basic_uid)return "uid:" + std::to_string(basic_uid->uid) + " uuid:" + basic_uid->uuid;
            return "empty";
        }

        // 比较操作符（基于uid值，内部优化用）
        bool operator==(const UID& other) const {
            if (!basic_uid || !other.basic_uid) return false;
            return basic_uid->uid == other.basic_uid->uid;
        }
        bool operator<(const UID& other) const {
            if (!basic_uid || !other.basic_uid) return false;
            return basic_uid->uuid < other.basic_uid->uuid;
        }

        // 比较操作符(string)（直接比较UUID字符串）
        bool operator==(const std::string& str) const {
            if (!basic_uid) return false;
            return basic_uid->uuid == str;
        }

        // 赋值操作符（支持字符串赋值）
        void operator=(const std::string uuid) {
            if(basic_uid)uid_manager::getInstance().delete_uid(basic_uid);
            basic_uid = uid_manager::getInstance().get_uid(std::move(uuid));
        }

        // 赋值操作符（支持UID赋值）
        void operator=(const UID& other) {
            if (basic_uid)uid_manager::getInstance().delete_uid(basic_uid);
            basic_uid = uid_manager::getInstance().get_uid(other.basic_uid->uuid);
        }


        // 输出流操作符
        friend std::ostream& operator<<(std::ostream& os, const UID& uid) {
            os << "uid:" << uid.basic_uid->uid << " uuid:" << uid.basic_uid->uuid;
            return os;
        }
    };
}