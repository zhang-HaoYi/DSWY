# 通用注册表 API 字典

通用注册表子模块（`runtime/registry`，编译目标 `mylib_runtime_registry`）提供线程安全的键值存储与类型/工厂注册能力。主体为 header-only（inline 实现），`src/runtime/registry/registry.cpp` 仅作为编译库翻译单元占位；无第三方依赖，全平台可用。错误统一以 `mylib::result<T,E>` 返回。

## value_type

```cpp
namespace runtime::registry

// 值类型枚举
enum class value_type {
    null,      // 空值
    boolean,   // 布尔
    integer,   // 64 位整数
    number,    // 浮点数
    string,    // 字符串
    blob       // 二进制数据
};
```

---

## RegistryValue（registry.hpp）

### 头文件

```cpp
#include "runtime/registry/registry.hpp"
```

### 类定义

```cpp
class RegistryValue {
public:
    using storage_type = std::variant<std::monostate, bool, int64_t, double,
                                      std::string, std::vector<uint8_t>>;

    RegistryValue();                                            // 默认空值
    explicit RegistryValue(bool v);
    explicit RegistryValue(int v);
    explicit RegistryValue(int64_t v);
    explicit RegistryValue(double v);
    explicit RegistryValue(const std::string& v);
    RegistryValue(std::string&& v);
    explicit RegistryValue(const char* v);
    explicit RegistryValue(const std::vector<uint8_t>& v);
    RegistryValue(std::vector<uint8_t>&& v);

    // 静态构造辅助
    static RegistryValue from_bool(bool v);
    static RegistryValue from_integer(int64_t v);
    static RegistryValue from_number(double v);
    static RegistryValue from_string(std::string v);
    static RegistryValue from_blob(std::vector<uint8_t> v);

    value_type type() const noexcept;      // 当前值类型
    bool is_null() const noexcept;         // 是否为空值

    template<typename T> mylib::result<T> get_t() const;  // 类型化取值，不匹配返回 invalid_argument
    std::string to_string() const;         // 调试文本表示（blob 显示为 [blob:N B]）

    bool operator==(const RegistryValue&) const noexcept;
    bool operator!=(const RegistryValue&) const noexcept;

    const storage_type& storage() const noexcept;  // 底层存储访问
    storage_type& storage() noexcept;

private:
    storage_type storage_{};
};
```

### 使用示例

```cpp
using runtime::registry::RegistryValue;

RegistryValue v1 = RegistryValue::from_integer(42);       // 整数值
RegistryValue v2 = RegistryValue::from_string("hello");   // 字符串
RegistryValue v3(true);                                   // 布尔值

auto got = v1.get_t<int64_t>();  // mylib::result<int64_t>
```

---

## KeyValueRegistry（registry.hpp）

### 类定义

```cpp
class KeyValueRegistry {
public:
    using value_t = RegistryValue;

    // —— 写入 ——
    mylib::result<void> set_value(const std::string& key, const RegistryValue& value);
    mylib::result<void> set_value(const std::string& key, RegistryValue&& value);
    mylib::result<void> set_int(const std::string& key, int64_t v);
    mylib::result<void> set_double(const std::string& key, double v);
    mylib::result<void> set_string(const std::string& key, const std::string& v);
    mylib::result<void> set_bool(const std::string& key, bool v);
    mylib::result<void> set_blob(const std::string& key, std::vector<uint8_t> v);

    // —— 读取 ——
    mylib::result<RegistryValue> get_value(const std::string& key) const;  // 键不存在返回 not_found
    template<typename T> mylib::result<T> get(const std::string& key) const;  // 类型不匹配返回 invalid_argument

    bool has_key(const std::string& key) const;   // 是否存在键
    bool contains(const std::string& key) const;  // 同 has_key

    bool remove(const std::string& key);         // 删除键，成功返回 true
    void clear();                                // 清空注册表
    std::size_t size() const;                    // 条目数量
    std::vector<std::string> keys() const;       // 返回所有键（无序）
    std::string dump() const;                    // 文本序列化（按键排序，供调试）
};
```

### 说明

- 线程安全：所有读写均以 `std::mutex` 保护，可在任意线程并发调用。
- 错误语义：`get_value` / `get<T>` 对不存在的键返回 `not_found`；`get<T>` 对类型不匹配返回 `invalid_argument`（消息为中文）。

### 使用示例

```cpp
#include "runtime/registry/registry.hpp"
#include <cstdint>

runtime::registry::KeyValueRegistry reg;

// 写入
reg.set_int("epoch", 10);
reg.set_double("lr", 0.001);
reg.set_string("name", "mylib");
reg.set_bool("enabled", true);

// 读取
auto epoch = reg.get<int64_t>("epoch");     // result<int64_t>，成功 10
auto lr    = reg.get<double>("lr");
if (epoch.ok()) { /* 使用 epoch.value() */ }

// 存在性与删除
bool has = reg.has_key("epoch");
bool removed = reg.remove("epoch");

// 序列化（调试）
std::string dump = reg.dump();  // "enabled = true\nlr = 0.001000\nname = mylib\n"
```

---

## 全局 / 线程局部注册表（registry.hpp）

### 函数

```cpp
// 按 pattern 返回命名全局注册表（懒创建），pattern 默认为 "default"
runtime::registry::KeyValueRegistry& registry(const std::string& pattern = "default");

// 返回当前线程独立的局部注册表
runtime::registry::KeyValueRegistry& thread_registry();
```

### 使用示例

```cpp
// 全局命名注册表
auto& g = runtime::registry::registry();          // 默认 "default"
auto& cfg = runtime::registry::registry("config"); // 命名注册表

// 线程局部注册表（每线程独立）
auto& tl = runtime::registry::thread_registry();
```

---

## TypeRegistry（type_registry.hpp）

### 头文件

```cpp
#include "runtime/registry/type_registry.hpp"
```

### 说明

`TypeRegistry` 提供按名称注册「无参构造器 · 类型擦除工厂」的运行时类型映射，弥补 C++ 原生缺少运行时类型注册的不足，供插件扩展使用。线程安全。

### 类定义

```cpp
class TypeRegistry {
public:
    using creator_fn = std::function<std::shared_ptr<void>()>;

    // 注册构造器；重名默认返回 already_exists，overwrite=true 可覆盖
    mylib::result<void> register_creator(const std::string& name, creator_fn fn,
                                         bool overwrite = false);
    // 便捷注册：为类型 T 注册无参构造器
    template<typename T>
    mylib::result<void> register_type(const std::string& name, bool overwrite = false);

    // 按名称创建对象，未知类型返回 not_found
    mylib::result<std::shared_ptr<void>> create(const std::string& name) const;
    // 便捷创建：按名称创建指定类型 T 的对象（static_pointer_cast 转换）
    template<typename T>
    mylib::result<std::shared_ptr<T>> create_typed(const std::string& name) const;

    bool unregister(const std::string& name);   // 注销类型，成功返回 true
    bool has(const std::string& name) const;    // 是否存在指定类型
    std::vector<std::string> names() const;     // 返回所有已注册类型名（无序）
    void clear();                               // 清空注册表
    std::size_t size() const;                   // 已注册类型数量
};

// 全局类型注册表单例
runtime::registry::TypeRegistry& type_registry_index();
```

### 使用示例

```cpp
#include "runtime/registry/type_registry.hpp"

struct PluginBase { virtual ~PluginBase() = default; };
struct HelloPlugin : PluginBase {
    std::string say() const { return "hello"; }
};

// 直接使用全局单例
auto& reg = runtime::registry::type_registry_index();

// 注册类型
reg.register_type<HelloPlugin>("hello");

// 按名称创建
auto obj = reg.create_typed<HelloPlugin>("hello");
if (obj.ok()) {
    auto& plugin = *obj.value();
    // plugin.say() == "hello"
}

// 便捷：自建注册表实例
runtime::registry::TypeRegistry local;
local.register_creator("plugin", [] { return std::make_shared<HelloPlugin>(); });
```