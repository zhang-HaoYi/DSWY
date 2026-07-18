#pragma once

#include "../config.hpp"
#include <string>
#include <cstdint>
#include <set>
#include <unordered_map>
#include <mutex>
#include <ostream>

namespace uid {

struct uid_basic {
    long long uid;
    std::string uuid;
    int num = 0;
};

class MYLIB_API uid_manager {
public:
    static uid_manager& getInstance();
    
    uid_basic* get_uid(std::string uuid);
    void delete_uid(uid_basic* uid);
    
    ~uid_manager();

private:
    uid_manager() = default;
    uid_manager(const uid_manager&) = delete;
    uid_manager& operator=(const uid_manager&) = delete;
    
    bool running = true;
    long long quantity = 0;
    std::set<long long> free_uids;
    std::unordered_map<std::string, uid_basic*> uids;
    std::mutex mtx;
};

class MYLIB_API UID {
public:
    explicit UID(std::string uuid);
    UID(const UID& other);
    UID();
    ~UID();
    
    void generate();
    void set(std::string uuid);
    
    long long get_uid() const;
    std::string get_uuid() const;
    std::string to_string() const;
    
    bool operator==(const UID& other) const;
    bool operator<(const UID& other) const;
    bool operator==(const std::string& str) const;
    
    void operator=(const std::string uuid);
    void operator=(const UID& other);
    
    friend std::ostream& operator<<(std::ostream& os, const UID& uid);

private:
    uid_basic* basic_uid = nullptr;
};

} // namespace uid
