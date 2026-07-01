#include <iostream>
#include <cassert>
#include "server/database/database.h"

void test_basic_operations() {
    mycloud::Database db;
    
    // 测试初始化
    assert(db.initialize(":memory:")); // 内存数据库用于测试
    
    // 测试插入文件
    mycloud::FileMetadata file;
    file.name = "test.txt";
    file.path = "/test.txt";
    file.size = 1024;
    file.type = mycloud::FileType::FILE;
    file.created_time = 1000000;
    file.modified_time = 1000000;
    file.parent_id = 0;
    
    uint64_t file_id = db.insert_file(file);
    assert(file_id > 0);
    
    // 测试查询文件
    auto retrieved = db.get_file(file_id);
    assert(retrieved.has_value());
    assert(retrieved->name == "test.txt");
    assert(retrieved->size == 1024);
    
    // 测试更新文件
    retrieved->size = 2048;
    assert(db.update_file(*retrieved));
    
    auto updated = db.get_file(file_id);
    assert(updated.has_value());
    assert(updated->size == 2048);
    
    // 测试删除文件
    assert(db.delete_file(file_id));
    assert(!db.get_file(file_id).has_value());
    
    std::cout << "数据库基础操作测试通过!" << std::endl;
}

void test_directory_operations() {
    mycloud::Database db;
    assert(db.initialize(":memory:"));
    
    // 创建根目录
    mycloud::FileMetadata root;
    root.name = "/";
    root.path = "/";
    root.type = mycloud::FileType::DIRECTORY;
    root.parent_id = 0;
    
    uint64_t root_id = db.insert_file(root);
    assert(root_id > 0);
    
    // 创建子目录
    mycloud::FileMetadata subdir;
    subdir.name = "documents";
    subdir.path = "/documents";
    subdir.type = mycloud::FileType::DIRECTORY;
    subdir.parent_id = root_id;
    
    uint64_t subdir_id = db.insert_file(subdir);
    assert(subdir_id > 0);
    
    // 测试列出目录内容
    auto children = db.list_directory(root_id);
    assert(children.size() == 1);
    assert(children[0].name == "documents");
    
    std::cout << "目录操作测试通过!" << std::endl;
}

int main() {
    test_basic_operations();
    test_directory_operations();
    return 0;
}