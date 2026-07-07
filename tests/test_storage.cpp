#include <iostream>
#include <cassert>
#include <fstream>
#include <filesystem>
#include "server/storage/storage_manager.h"

void test_file_upload_download() {
    // 创建临时目录
    std::string temp_dir = "temp_storage_test";
    std::filesystem::create_directories(temp_dir);
    
    mycloud::StorageManager storage;
    assert(storage.initialize(temp_dir));
    
    // 测试上传文件
    std::string test_content = "Hello, my-cloud!";
    std::string test_path = "/test.txt";
    
    auto file_id = storage.upload_file(test_path, test_content);
    assert(file_id > 0);
    
    // 测试下载文件
    auto content = storage.download_file(file_id);
    assert(content.has_value());
    assert(*content == test_content);
    
    // 清理
    std::filesystem::remove_all(temp_dir);
    std::cout << "文件上传下载测试通过!" << std::endl;
}

void test_directory_operations() {
    std::string temp_dir = "temp_storage_test2";
    std::filesystem::create_directories(temp_dir);
    
    mycloud::StorageManager storage;
    assert(storage.initialize(temp_dir));
    
    // 测试创建目录
    assert(storage.create_directory("/documents"));
    assert(storage.create_directory("/images"));
    
    // 测试列出目录
    auto files = storage.list_directory("/");
    assert(files.size() == 2);
    
    // 清理
    std::filesystem::remove_all(temp_dir);
    std::cout << "目录操作测试通过!" << std::endl;
}

int main() {
    test_file_upload_download();
    test_directory_operations();
    return 0;
}