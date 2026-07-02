#pragma once

#include <string>
#include <vector>
#include <optional>
#include <memory>
#include "common/types.h"
#include "server/database/database.h"

namespace mycloud {

class StorageManager {
public:
    StorageManager();
    ~StorageManager();
    
    // 初始化存储管理器
    bool initialize(const std::string& storage_path);
    
    // 文件操作
    uint64_t upload_file(const std::string& path, const std::string& content);
    uint64_t upload_file(const std::string& path, const std::vector<uint8_t>& data);
    std::optional<std::string> download_file(uint64_t file_id);
    std::optional<std::vector<uint8_t>> download_file_data(uint64_t file_id);
    bool delete_file(uint64_t file_id);
    bool move_file(uint64_t file_id, const std::string& new_path);
    
    // 目录操作
    bool create_directory(const std::string& path);
    std::vector<FileMetadata> list_directory(const std::string& path);
    
    // 文件信息
    std::optional<FileMetadata> get_file_info(uint64_t file_id);
    std::optional<FileMetadata> get_file_info_by_path(const std::string& path);
    
    // 存储统计
    uint64_t get_total_size();
    uint64_t get_file_count();
    
private:
    std::string calculate_hash(const std::string& content);
    std::string calculate_hash(const std::vector<uint8_t>& data);
    std::string get_storage_path(uint64_t file_id);
    
    std::unique_ptr<Database> database_;
    std::string storage_path_;
    bool initialized_ = false;
};

} // namespace mycloud