# 模板代码清单

本文档记录了项目中无法分离到 .cpp 文件的模板代码，这些代码必须保留在头文件中。

## 一、必须保留在头文件的模板类

### 1. thread/task_token.h
- **模板类**: `task_token<T>`
- **原因**: 模板类，类型参数 T 在编译时确定
- **处理方式**: 保留在头文件，添加 MYLIB_API 到成员函数声明

### 2. AI/network/rl/q_learning.h
- **模板类**: `q_learning_value<State, Action>`, `q_learning<State, Action>`, `q_learning_agent<State, Action>`
- **原因**: 模板类，状态和动作类型参数在编译时确定
- **处理方式**: 保留在头文件

### 3. rhi/asset/asset_manager.h
- **模板类**: `asset_handle<T>`
- **原因**: 模板类，资源类型参数 T 在编译时确定
- **处理方式**: 保留在头文件

### 4. python/resource_manager.h
- **模板结构**: `Resource<T>`
- **模板成员函数**: `allocate_resource<T>`, `release_resource<T>`, `get_resource<T>`
- **原因**: 模板代码
- **处理方式**: 保留在头文件

## 二、必须保留在头文件的模板成员函数

### 1. thread/pool.h
- **模板成员函数**: `submit<Func, Args...>`
- **原因**: 可变参数模板，返回类型依赖模板参数
- **处理方式**: 实现保留在头文件，类其他部分可分离

### 2. rhi/material/material_base.h
- **模板成员函数**: `set_param<T>`, `get_param<T>`
- **原因**: 模板成员函数，参数类型 T 在编译时确定
- **处理方式**: 实现保留在头文件，类其他部分可分离

## 三、第三方 Header-Only 库

### 1. argparse/argparse.hpp
- **类型**: 第三方库
- **处理方式**: 保持原样，不修改

### 2. stb_image.h / stb_truetype.h
- **类型**: 第三方库
- **处理方式**: 保持原样，不修改

## 四、分离策略

### 可分离的代码
- 非模板类的成员函数实现
- 非模板函数实现
- 全局变量定义
- 静态变量初始化

### 不可分离的代码
- 模板类定义
- 模板函数定义
- inline 函数
- constexpr 函数
- 第三方 header-only 库

## 五、分离时的特殊处理

### inline 全局变量
```cpp
// 重构前
inline bool log_enable = true;
inline log_manager mes;

// 重构后
MYLIB_API bool& get_log_enable();
MYLIB_API log_manager& get_log_manager();
```

### 模板类中的非模板成员函数
可以将非模板成员函数分离到 .cpp 文件：
```cpp
// 头文件
template<typename T>
class task_token {
public:
    T get();
    void wait();
    uint64_t id() const;
private:
    uint64_t id_;
    std::future<T> future_;
};

// 源文件（仅非模板函数）
template<typename T>
uint64_t task_token<T>::id() const { return id_; }
```

注意：模板类的所有成员函数实现仍需在头文件中可见，上述示例仅说明概念。
