# my-cloud 客户端重构实施计划

> **执行方式:** 内联执行，按任务顺序实施

**目标:** 重构my-cloud客户端，API严格对接my-lib库接口，UI仿百度网盘风格

**架构:** 客户端 = API通信层(ApiClient) + Window UI层(MainWindow + FileListWidget)，不修改服务端

**技术栈:** my-lib Window UI、network::api::http_client、nlohmann/json

## 全局约束

- 服务端代码不动（api_server.cpp/h、storage_manager、database）
- 不使用emoji字符（字符输出函数不支持），logo文字留空
- 保持现有ApiResult/ApiClient/FileMetadata/FileType等公共类型不变
- 保持测试文件可编译通过
- 严格使用 my-lib 库提供的控件（button、status_bar、popup_manager、sidebar、context_menu等）

---

### Task 1: API客户端重构

**Files:**
- Modify: `src/client/network/api_client.h` (全文件重写)
- Modify: `src/client/network/api_client.cpp` (全文件重写)
- Test: `tests/test_client_network.cpp` (验证编译)

**说明:**
- 保持所有public方法签名不变（initialize、list_files、upload_file、download_file、delete_file、create_directory、move_file）
- 保持ApiResult、UploadProgressCallback、DownloadProgressCallback类型不变
- 内部实现使用 `network::api::http_client` 严格按库接口调用
- 统一JSON解析流程
- URL构建统一使用 build_url 方法

**关键接口不变:**
```cpp
bool initialize(const std::string& server_url);
std::vector<FileMetadata> list_files(const std::string& path);
std::future<std::vector<FileMetadata>> list_files_async(const std::string& path);
ApiResult upload_file(const std::string& path, const std::vector<uint8_t>& data, UploadProgressCallback progress = nullptr);
ApiResult upload_file_from_path(const std::string& remote, const std::string& local, UploadProgressCallback progress = nullptr);
std::future<ApiResult> upload_file_async(const std::string& path, const std::vector<uint8_t>& data);
std::optional<std::vector<uint8_t>> download_file(const std::string& path, DownloadProgressCallback progress = nullptr);
ApiResult download_file_to_path(const std::string& remote, const std::string& local, DownloadProgressCallback progress = nullptr);
std::future<std::optional<std::vector<uint8_t>>> download_file_async(const std::string& path);
ApiResult delete_file(const std::string& path);
std::future<ApiResult> delete_file_async(const std::string& path);
ApiResult create_directory(const std::string& path);
std::future<ApiResult> create_directory_async(const std::string& path);
ApiResult move_file(const std::string& source, const std::string& dest);
std::future<ApiResult> move_file_async(const std::string& source, const std::string& dest);
bool is_connected() const;
bool check_connection();
std::string get_server_url() const;
std::string get_last_error() const;
```

---

### Task 2: 主窗口UI重构（头文件）

**Files:**
- Modify: `src/client/ui/main_window.h` (全文件重写)

**说明:**
- 使用 `ui::control::status_bar` 替代 `toolbar*` 做状态栏
- 使用 `ui::control::button` 控件管理工具栏按钮
- 使用 `ui::control::sidebar` 保持侧边栏（已有）
- 使用 `ui::control::popup_manager` 管理弹窗
- 使用 `ui::control::context_menu` 管理右键菜单
- 使用 `ui::control::split_panel` 管理主区域分隔（可选）
- 添加 `get_title()` / `set_title()` 方法（test_client_ui.cpp 需要）
- 简化布局管理，通过 `on_parent_resize` 响应窗口变化
- 去掉硬编码的 MainWindowStyle，使用 theme 系统
- 颜色方案：百度网盘风格蓝色 #1677FF

---

### Task 3: 主窗口实现重构

**Files:**
- Modify: `src/client/ui/main_window.cpp` (全文件重写)

**说明:**
- 布局结构：
  ```
  +--------------------------------------------------+
  | 标题栏: [    my-cloud    ] [当前路径]              | 48px
  +--------------------------------------------------+
  | 工具栏: [←返回] [↑上传] [+新建] [↻刷新] [🗑删除]  | 44px
  +----------+---------------------------------------+
  | 侧边栏   | 文件列表区域                            |
  | 200px    | 表头: 名称 | 大小 | 修改时间 | 操作    |
  |          | 文件行...                              |
  | 全部文件  |                                      |
  | 图片     |                                      |
  | 视频     |                                      |
  | 文档     |                                      |
  | 音乐     |                                      |
  +----------+---------------------------------------+
  | 状态栏: [就绪/加载中...]              [N个文件]   | 28px
  +--------------------------------------------------+
  ```
- 标题栏自定义渲染：蓝色渐变背景 + "my-cloud" 文字 + 路径显示
- 工具栏用 `button` 控件，带悬停/按下动画
- 文件操作弹窗用 `popup_manager`
- 右键菜单用 `context_menu`
- 文件列表用重构后的 FileListWidget
- 响应式布局：窗口resize时自动调整各区域大小
- 状态栏使用 `status_bar` 控件

---

### Task 4: 文件列表控件重构

**Files:**
- Modify: `src/client/ui/file_list_widget.h` (重构)
- Modify: `src/client/ui/file_list_widget.cpp` (重构)

**说明:**
- 保持外部接口不变（set_files、get_files、set_filter、set_column_widths等）
- 修复双击事件处理（当前在鼠标释放时总是返回true，导致无法检测双击）
- 添加右键菜单支持（返回选中索引，由MainWindow创建context_menu）
- 更好的滚动条交互
- 列排序支持（点击表头排序）
- 使用Unicode字符代替emoji做文件类型图标（保持现有模式）
- 保持 `get_type_color` 静态方法（被外部依赖）

---

### Task 5: 入口文件和测试更新

**Files:**
- Modify: `src/client/main.cpp` (微调)
- Modify: `tests/test_client_ui.cpp` (补充)
- Modify: `tests/test_client_network.cpp` (补充)
- Modify: `tests/test_integration.cpp` (如需要)

**说明:**
- main.cpp 保持逻辑不变
- 测试文件补充新API的验证
- 确保所有测试能编译通过
