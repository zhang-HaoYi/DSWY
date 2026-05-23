# Office 模块实现方案

## 模块概述

Office 模块提供对 Microsoft Office 文档（Word、Excel、PowerPoint）的读写操作能力，采用 header-only 实现方式，与项目现有代码风格保持一致。

---

## 目录结构

```
include/office/
├── word_document.h          # Word 文档处理模块
├── excel_spreadsheet.h      # Excel 电子表格模块
├── powerpoint_presentation.h # PowerPoint 演示文稿模块
```

---

## 设计规范

### 命名规范

- 文件名：snake_case（如 `word_document.h`）
- 命名空间：snake_case（如 `office`、`word`、`excel`、`powerpoint`）
- 类名：snake_case（如 `word_document`、`excel_workbook`）
- 函数名：snake_case（如 `open_file`、`save_as`）
- 枚举名：snake_case（如 `word_error`、`excel_error`）
- 结构体名：snake_case（如 `cell_format`、`slide_options`）

### 代码风格

- 采用 header-only 实现（所有函数使用 `inline`）
- 使用 `#pragma once` 作为头文件保护
- 错误处理采用 `enum class` + `to_string` 转换函数
- 返回值采用 `std::pair<result_type, error_enum>` 结构
- 日志输出使用 `print()` 函数（来自 `../message/print.h`）
- 路径操作使用 `std::filesystem`（命名空间别名 `sf`）

### 返回值结构

所有操作的返回值必须包含完整的错误信息，采用以下模式：

```cpp
// 模式 1：简单返回（无额外数据）
enum class xxx_error {
    success,
    not_found,
    permission_denied,
    invalid_path,
    parse_error,
    save_error,
    system_error
};

// 模式 2：带数据的返回
std::pair<result_type, xxx_error> function_name(...);

// 模式 3：批量操作返回
std::pair<std::vector<result_type>, xxx_error> function_name(...);
```

---

## 依赖说明

### 可复用的现有代码

以下现有代码**必须复用**，**不得修改或重复实现**：

| 功能 | 路径 | 用途 |
|------|------|------|
| 日志输出 | `../message/print.h` | 模块日志、错误提示 |
| 文件读取 | `../file/file.h` | 文本文件内容读取 |
| 路径操作 | `../file/path.h` | 路径处理、目录创建、文件搜索 |
| 线程池 | `../thread/pool.h` | 异步任务处理 |
| UID管理 | `../id/uid.h` | 文档唯一标识 |

### 需要的外部依赖

Office 文档处理需要以下 vcpkg 管理的第三方库：

| 库名 | 用途 | vcpkg 包名 |
|------|------|------------|
| **pugixml** | XML 解析（.docx/.xlsx/.pptx 本质为 ZIP+XML） | `pugixml` |
| **minizip** 或 **libzip** | ZIP 文件操作 | `minizip` 或 `libzip` |

> **注意**：如果上述依赖在当前项目中尚未安装，实现将**暂停**，需要用户确认安装依赖后再继续。

---

## 子模块一：word_document.h

### 功能范围

- 创建新 Word 文档（.docx）
- 读取现有 Word 文档内容
- 添加/修改文本段落
- 添加/修改标题
- 添加图片
- 添加表格
- 保存文档

### 核心类设计

```cpp
namespace office {
    namespace word {
        
        // 错误类型枚举
        enum class word_error {
            success,
            file_not_found,
            invalid_format,
            parse_error,
            save_failed,
            permission_denied,
            unsupported_feature,
            system_error
        };

        // 段落样式选项
        struct paragraph_options {
            std::string font_family = "Calibri";
            int font_size = 11;
            bool bold = false;
            bool italic = false;
            bool underline = false;
            std::string color = "000000";  // 十六进制颜色
            int alignment = 0;             // 0=左, 1=中, 2=右, 3=两端
        };

        // 表格单元格样式
        struct cell_format {
            std::string background_color = "FFFFFF";
            int border_size = 1;
            std::string border_color = "000000";
            paragraph_options text_options;
        };

        // 图片插入选项
        struct image_options {
            int width = 0;      // 0 表示保持原始宽度
            int height = 0;     // 0 表示保持原始高度
            int alignment = 0;  // 0=左, 1=中, 2=右
        };

        // Word 文档类
        class word_document {
        public:
            // 构造与析构
            word_document() = default;
            ~word_document() = default;

            // 禁止拷贝，允许移动
            word_document(const word_document&) = delete;
            word_document& operator=(const word_document&) = delete;
            word_document(word_document&&) = default;
            word_document& operator=(word_document&&) = default;

            // 文档操作
            word_error new_document();
            word_error open(const sf::path& file_path);
            word_error save(const sf::path& file_path);
            word_error save_as(const sf::path& file_path);

            // 内容操作
            word_error add_paragraph(const std::string& text, const paragraph_options& options = {});
            word_error add_heading(const std::string& text, int level = 1);
            word_error add_image(const sf::path& image_path, const image_options& options = {});
            word_error add_table(int rows, int cols, const std::vector<std::vector<std::string>>& data,
                               const std::vector<std::vector<cell_format>>& formats = {});

            // 读取操作
            std::pair<std::vector<std::string>, word_error> get_paragraphs() const;
            std::pair<std::vector<std::string>, word_error> get_headings() const;

            // 属性访问
            sf::path file_path() const { return file_path_; }
            bool is_open() const { return is_open_; }
            bool is_modified() const { return is_modified_; }

        private:
            sf::path file_path_;
            bool is_open_ = false;
            bool is_modified_ = false;

            // 内部 XML 解析和生成逻辑
            // ...（实现细节）
        };

        // 工具函数
        inline std::string word_error_to_string(word_error error);
    }
}
```

### 返回值示例

```cpp
// 打开文档
auto doc = std::make_unique<word::word_document>();
word::word_error err = doc->open("test.docx");
if (err != word::word_error::success) {
    print(MES::_err, "<office::word> 打开文档失败: " + word::word_error_to_string(err));
}

// 读取段落
auto [paragraphs, err] = doc->get_paragraphs();
if (err == word::word_error::success) {
    for (const auto& p : paragraphs) {
        print(MES::_inf, "<office::word> 段落内容: " + p);
    }
}
```

---

## 子模块二：excel_spreadsheet.h

### 功能范围

- 创建新 Excel 工作簿（.xlsx）
- 读取现有 Excel 文件（.xlsx）
- 工作表（Sheet）管理：创建、删除、重命名、切换
- 单元格读写
- 单元格格式设置（字体、颜色、对齐、边框）
- 批量数据写入
- 公式支持（基础公式）
- 保存文件

> **注意**：仅支持 .xlsx 格式（Office 2007+），不支持旧版 .xls 二进制格式。

### 核心类设计

```cpp
namespace office {
    namespace excel {

        // 错误类型枚举
        enum class excel_error {
            success,
            file_not_found,
            invalid_format,
            parse_error,
            save_failed,
            permission_denied,
            sheet_not_found,
            cell_out_of_range,
            unsupported_feature,
            system_error
        };

        // 单元格位置
        struct cell_position {
            int row;    // 从 0 开始
            int col;    // 从 0 开始

            // 转换为 Excel 风格引用（如 A1, B2）
            std::string to_string() const;
            static cell_position from_string(const std::string& ref);
        };

        // 单元格格式
        struct cell_format {
            std::string font_family = "Calibri";
            int font_size = 11;
            bool bold = false;
            bool italic = false;
            bool underline = false;
            std::string font_color = "000000";
            std::string background_color = "FFFFFF";
            int horizontal_align = 0;  // 0=左, 1=中, 2=右
            int vertical_align = 0;    // 0=上, 1=中, 2=下
            bool wrap_text = false;
        };

        // 工作表信息
        struct sheet_info {
            std::string name;
            int index;
            bool is_active;
        };

        // Excel 工作簿类
        class excel_workbook {
        public:
            // 构造与析构
            excel_workbook() = default;
            ~excel_workbook() = default;

            // 禁止拷贝，允许移动
            excel_workbook(const excel_workbook&) = delete;
            excel_workbook& operator=(const excel_workbook&) = delete;
            excel_workbook(excel_workbook&&) = default;
            excel_workbook& operator=(excel_workbook&&) = default;

            // 工作簿操作
            excel_error new_workbook();
            excel_error open(const sf::path& file_path);
            excel_error save(const sf::path& file_path);
            excel_error save_as(const sf::path& file_path);

            // 工作表管理
            excel_error add_sheet(const std::string& name);
            excel_error remove_sheet(const std::string& name);
            excel_error remove_sheet(int index);
            excel_error rename_sheet(int index, const std::string& new_name);
            excel_error activate_sheet(const std::string& name);
            excel_error activate_sheet(int index);

            // 单元格读写
            excel_error write_cell(int row, int col, const std::string& value);
            excel_error write_cell(int row, int col, double value);
            excel_error write_cell(int row, int col, const std::string& value, const cell_format& format);
            std::pair<std::string, excel_error> read_cell(int row, int col) const;
            std::pair<std::string, excel_error> read_cell(const cell_position& pos) const;

            // 区域操作
            excel_error write_range(int start_row, int start_col,
                                   const std::vector<std::vector<std::string>>& data);
            std::pair<std::vector<std::vector<std::string>>, excel_error>
                read_range(int start_row, int start_col, int end_row, int end_col) const;

            // 公式
            excel_error write_formula(int row, int col, const std::string& formula);

            // 查询
            std::pair<std::vector<sheet_info>, excel_error> get_sheets() const;
            std::pair<int, excel_error> get_active_sheet_index() const;
            std::pair<std::string, excel_error> get_active_sheet_name() const;

            // 属性访问
            sf::path file_path() const { return file_path_; }
            bool is_open() const { return is_open_; }
            bool is_modified() const { return is_modified_; }

        private:
            sf::path file_path_;
            bool is_open_ = false;
            bool is_modified_ = false;
            int active_sheet_index_ = 0;

            // 内部数据结构
            // ...（实现细节）
        };

        // 工具函数
        inline std::string excel_error_to_string(excel_error error);
    }
}
```

### 返回值示例

```cpp
// 创建工作簿
auto wb = std::make_unique<excel::excel_workbook>();
excel::excel_error err = wb->new_workbook();

// 写入数据
err = wb->write_cell(0, 0, "姓名");
err = wb->write_cell(0, 1, "年龄");

excel::cell_format header_fmt;
header_fmt.bold = true;
header_fmt.background_color = "4472C4";
header_fmt.font_color = "FFFFFF";
err = wb->write_cell(0, 0, "标题", header_fmt);

// 批量写入
std::vector<std::vector<std::string>> data = {
    {"Alice", "25"},
    {"Bob", "30"},
    {"Charlie", "28"}
};
err = wb->write_range(1, 0, data);

// 读取数据
auto [value, err] = wb->read_cell(1, 0);
if (err == excel::excel_error::success) {
    print(MES::_inf, "<office::excel> 单元格 A2: " + value);
}

// 保存
err = wb->save("output.xlsx");
```

---

## 子模块三：powerpoint_presentation.h

### 功能范围

- 创建新 PowerPoint 演示文稿（.pptx）
- 读取现有 PowerPoint 文件
- 幻灯片管理：添加、删除、复制、移动
- 文本框操作
- 图片插入
- 形状绘制（矩形、圆形、线条等基础形状）
- 幻灯片版式（Layout）支持
- 保存文件

### 核心类设计

```cpp
namespace office {
    namespace powerpoint {

        // 错误类型枚举
        enum class ppt_error {
            success,
            file_not_found,
            invalid_format,
            parse_error,
            save_failed,
            permission_denied,
            slide_not_found,
            unsupported_feature,
            system_error
        };

        // 位置与尺寸
        struct position {
            int x = 0;
            int y = 0;
            int width = 0;
            int height = 0;
        };

        // 文本框选项
        struct text_box_options {
            std::string font_family = "Calibri";
            int font_size = 18;
            bool bold = false;
            bool italic = false;
            std::string color = "000000";
            int alignment = 0;  // 0=左, 1=中, 2=右
        };

        // 图片选项
        struct image_options {
            int width = 0;
            int height = 0;
            bool maintain_aspect_ratio = true;
        };

        // 形状类型
        enum class shape_type {
            rectangle,
            ellipse,
            line,
            rounded_rectangle,
            triangle
        };

        // 形状选项
        struct shape_options {
            shape_type type = shape_type::rectangle;
            std::string fill_color = "4472C4";
            std::string line_color = "000000";
            int line_width = 1;
        };

        // 幻灯片信息
        struct slide_info {
            int index;
            std::string layout_name;
            bool has_title;
            bool has_content;
        };

        // PowerPoint 演示文稿类
        class ppt_presentation {
        public:
            // 构造与析构
            ppt_presentation() = default;
            ~ppt_presentation() = default;

            // 禁止拷贝，允许移动
            ppt_presentation(const ppt_presentation&) = delete;
            ppt_presentation& operator=(const ppt_presentation&) = delete;
            ppt_presentation(ppt_presentation&&) = default;
            ppt_presentation& operator=(ppt_presentation&&) = default;

            // 演示文稿操作
            ppt_error new_presentation();
            ppt_error open(const sf::path& file_path);
            ppt_error save(const sf::path& file_path);
            ppt_error save_as(const sf::path& file_path);

            // 幻灯片管理
            ppt_error add_slide(const std::string& layout_name = "Title and Content");
            ppt_error remove_slide(int index);
            ppt_error duplicate_slide(int index);
            ppt_error move_slide(int from_index, int to_index);

            // 内容操作
            ppt_error add_title(int slide_index, const std::string& title);
            ppt_error add_text_box(int slide_index, const std::string& text,
                                 const position& pos, const text_box_options& options = {});
            ppt_error add_image(int slide_index, const sf::path& image_path,
                              const position& pos, const image_options& options = {});
            ppt_error add_shape(int slide_index, const position& pos,
                              const shape_options& options = {});

            // 查询
            std::pair<std::vector<slide_info>, ppt_error> get_slides() const;
            std::pair<int, ppt_error> get_slide_count() const;

            // 属性访问
            sf::path file_path() const { return file_path_; }
            bool is_open() const { return is_open_; }
            bool is_modified() const { return is_modified_; }

        private:
            sf::path file_path_;
            bool is_open_ = false;
            bool is_modified_ = false;

            // 内部数据结构
            // ...（实现细节）
        };

        // 工具函数
        inline std::string ppt_error_to_string(ppt_error error);
    }
}
```

### 返回值示例

```cpp
// 创建演示文稿
auto ppt = std::make_unique<powerpoint::ppt_presentation>();
powerpoint::ppt_error err = ppt->new_presentation();

// 添加幻灯片
err = ppt->add_slide("Title Slide");
err = ppt->add_slide("Title and Content");

// 设置标题
err = ppt->add_title(0, "项目汇报");

// 添加文本框
powerpoint::position pos{100, 200, 500, 100};
powerpoint::text_box_options txt_opts;
txt_opts.font_size = 14;
txt_opts.bold = true;
err = ppt->add_text_box(1, "关键成果", pos, txt_opts);

// 添加图片
powerpoint::position img_pos{50, 300, 400, 300};
err = ppt->add_image(1, "chart.png", img_pos);

// 添加形状
powerpoint::position shape_pos{500, 100, 100, 50};
powerpoint::shape_options shape_opts;
shape_opts.type = powerpoint::shape_type::rectangle;
shape_opts.fill_color = "4472C4";
err = ppt->add_shape(1, shape_pos, shape_opts);

// 保存
err = ppt->save("presentation.pptx");
```

---

## 实现技术细节

### .docx / .xlsx / .pptx 文件结构

所有现代 Office 文档（.docx、.xlsx、.pptx）本质上都是 **ZIP 压缩包**，内部包含 XML 文件。

```
document.docx
├── [Content_Types].xml
├── _rels/
│   └── .rels
├── docProps/
│   ├── app.xml
│   └── core.xml
└── word/
    ├── document.xml      # 主文档内容
    ├── styles.xml        # 样式定义
    ├── media/            # 嵌入的图片等媒体文件
    └── _rels/
        └── document.xml.rels
```

### 实现策略

1. **解压 ZIP**：使用 minizip 或 libzip 解压 .docx/.xlsx/.pptx 文件
2. **解析 XML**：使用 pugixml 解析和修改 XML 内容
3. **重新打包 ZIP**：将修改后的内容重新打包为 Office 文档

### Excel 处理

- **.xlsx**：ZIP+XML 结构，使用 pugixml + minizip 处理

---

## 错误处理统一规范

### 错误枚举统一模式

每个子模块定义自己的错误枚举：

```cpp
enum class xxx_error {
    success,           // 操作成功
    file_not_found,    // 文件不存在
    invalid_format,    // 文件格式无效
    parse_error,       // 解析失败
    save_failed,       // 保存失败
    permission_denied, // 权限不足
    system_error       // 系统错误
};
```

### 错误转字符串函数

```cpp
inline std::string xxx_error_to_string(xxx_error error) {
    switch (error) {
        case xxx_error::success:           return "success";
        case xxx_error::file_not_found:    return "file not found";
        case xxx_error::invalid_format:    return "invalid file format";
        case xxx_error::parse_error:       return "parse error";
        case xxx_error::save_failed:       return "save failed";
        case xxx_error::permission_denied: return "permission denied";
        case xxx_error::system_error:      return "system error";
        default:                           return "unknown error";
    }
}
```

### 日志输出模式

```cpp
// 成功
print(MES::_inf, "<office::word> 文档打开成功: " + path.string());

// 错误
print(MES::_err, "<office::word> 打开文档失败: " + path.string() + " - " + word_error_to_string(err));

// 警告
print(MES::_war, "<office::excel> 工作表不存在，已创建新工作表: " + name);

// 日志
print(MES::_log, "<office::ppt> 添加幻灯片: index=" + std::to_string(index));
```

---

## CMake 集成

在 `mylib/CMakeLists.txt` 中添加：

```cmake
# Office 模块头文件（header-only）
# 无需编译，只需包含头文件路径
target_include_directories(mylib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include/office
)

# 如果需要第三方库，添加 find_package 和 link
find_package(pugixml CONFIG REQUIRED)
find_package(minizip REQUIRED)

target_link_libraries(mylib PUBLIC
    pugixml::pugixml
    minizip::minizip
)
```

---

## 测试计划

建议在 `src/office/` 目录下创建测试文件：

```
src/office/
├── word_test.h          # Word 模块测试
├── excel_test.h         # Excel 模块测试
├── ppt_test.h           # PowerPoint 模块测试
└── office_test.h        # 综合测试入口
```

测试内容应覆盖：
1. 创建新文档/工作簿/演示文稿
2. 打开现有文件
3. 读取和写入内容
4. 格式设置
5. 保存文件
6. 错误处理（文件不存在、权限不足等）

---

## 注意事项

1. **不得修改现有代码**：所有现有模块（file、message、thread 等）只能复用，不能修改
2. **风格一致性**：必须严格遵循现有代码风格（命名、缩进、注释等）
3. **header-only**：Office 模块采用 header-only 实现，不需要单独编译
4. **线程安全**：如果涉及多线程操作，需要使用 `std::mutex` 保护共享数据
5. **路径支持**：使用 `std::filesystem::path` 处理路径，确保跨平台兼容性
6. **编码处理**：Office 文档内部使用 UTF-8 编码，注意与 Windows 环境的兼容

---

## 暂停条件

如果在实现过程中发现以下情况，**必须立即暂停**并报告：

1. 缺少必要的第三方库依赖（pugixml、minizip 等）
2. 现有模块的某些功能无法满足需求
3. 需要修改现有代码才能实现 Office 模块功能
4. 遇到不可预见的技术障碍
