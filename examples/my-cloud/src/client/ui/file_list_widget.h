#pragma once

#include <vector>
#include <string>
#include "common/types.h"

namespace mycloud {

class FileListWidget {
public:
    FileListWidget();
    ~FileListWidget();
    
    // 初始化组件
    bool initialize();
    
    // 文件列表操作
    void set_files(const std::vector<FileMetadata>& files);
    void clear();
    void refresh();
    
    // 选择操作
    std::vector<FileMetadata> get_selected_files() const;
    void select_all();
    void deselect_all();
    
    // 显示模式
    void set_view_mode(bool grid_mode);
    bool is_grid_mode() const;
    
private:
    std::vector<FileMetadata> files_;
    std::vector<size_t> selected_indices_;
    bool grid_mode_ = false;
    bool initialized_ = false;
};

} // namespace mycloud