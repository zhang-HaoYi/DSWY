#pragma once

#include <string>
#include <vector>
#include <optional>
#include <unordered_map>
#include <memory>
#include "common/types.h"

namespace mycloud {

class Database {
public:
    Database();
    ~Database();
    
    // 初始化数据库
    bool initialize(const std::string& db_path);
    
    // 文件操作
    uint64_t insert_file(const FileMetadata& file);
    std::optional<FileMetadata> get_file(uint64_t id);
    std::optional<FileMetadata> get_file_by_path(const std::string& path);
    bool update_file(const FileMetadata& file);
    bool delete_file(uint64_t id);
    
    // 目录操作
    std::vector<FileMetadata> list_directory(uint64_t parent_id);
    std::vector<FileMetadata> list_directory_by_path(const std::string& path);
    
    // 用户操作
    uint64_t insert_user(const User& user);
    std::optional<User> get_user(uint64_t id);
    std::optional<User> get_user_by_username(const std::string& username);
    bool update_user(const User& user);
    bool delete_user(uint64_t id);
    
    // 共享操作
    uint64_t insert_share(const Share& share);
    std::optional<Share> get_share(uint64_t id);
    std::optional<Share> get_share_by_code(const std::string& code);
    bool update_share(const Share& share);
    bool delete_share(uint64_t id);
    
    // 统计
    uint64_t get_file_count();
    uint64_t get_total_size();
    
private:
    void save_to_disk();
    void load_from_disk();
    void rebuild_indexes();

    std::unordered_map<uint64_t, FileMetadata> files_;
    std::unordered_map<uint64_t, User> users_;
    std::unordered_map<uint64_t, Share> shares_;
    std::unordered_map<std::string, uint64_t> file_path_index_;
    std::unordered_map<uint64_t, std::vector<uint64_t>> directory_index_;

    uint64_t next_file_id_ = 1;
    uint64_t next_user_id_ = 1;
    uint64_t next_share_id_ = 1;

    std::string db_path_;
    bool initialized_ = false;
};

} // namespace mycloud