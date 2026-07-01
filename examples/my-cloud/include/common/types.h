#pragma once

#include <cstdint>
#include <string>
#include <chrono>

namespace mycloud {

// 文件类型枚举
enum class FileType : uint32_t {
    FILE = 0,
    DIRECTORY = 1
};

// 文件元数据结构
struct FileMetadata {
    uint64_t id = 0;
    std::string path;
    std::string name;
    uint64_t size = 0;
    FileType type = FileType::FILE;
    uint64_t created_time = 0;
    uint64_t modified_time = 0;
    uint64_t parent_id = 0;
    std::string hash;
};

// 用户结构
struct User {
    uint64_t id = 0;
    std::string username;
    std::string password_hash;
    std::string salt;
    uint32_t permission = 0;
    uint64_t created_time = 0;
};

// 共享结构
struct Share {
    uint64_t id = 0;
    uint64_t file_id = 0;
    uint64_t user_id = 0;
    std::string share_code;
    uint32_t permission = 0;
    uint64_t expire_time = 0;
    uint64_t created_time = 0;
};

// API 响应结构
struct ApiResponse {
    bool success = false;
    std::string message;
    std::string data;
};

} // namespace mycloud