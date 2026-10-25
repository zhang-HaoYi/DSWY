# com_ptr 模块手册

> 模块文件：`include/CV/capture/com_ptr.h`（header-only，无对应 `.cpp`；模板全部内联）
> 职责：`CV::capture::ComPtr<T>` —— 轻量 RAII COM 智能指针，析构自动 `Release`，支持移动。
> 交叉链接：[screen_capture.md](./screen_capture.md)、[../README.md](../README.md)

> ⚠️ 整个头文件被 `#ifdef _WIN32` 包裹。非 Windows 下包含本头不产生任何符号。

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [完整示例](#6)
7. [常见问题](#7)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 只管"指针生命周期"，不做查询、不做 `AddRef` 计数管理、不做接口转换 |
| 存在理由 | `ScreenCapture` 需要持有 `ID3D11Device` 等 4 个 COM 接口。原 `CV_frame/screen_capture.h`（header-only 659 行）手写 `Release`，迁移时改为 RAII，见 `.cpp` 文件头注释 |
| 与微软 `Microsoft::WRL::ComPtr` 的关系 | 无关系，本类型是自实现的最小版本，只有本文列出的成员与运算符 |
| 设计要点 1 | 成员 `ptr` 是 `public`（`struct` 默认），可直接读写，绕过 RAII 时需自行负责 |
| 设计要点 2 | 重载了 `operator&`，可直接把 `ComPtr` 传给 COM 的输出参数 `T**` |
| 设计要点 3 | 禁拷贝、可移动。移动赋值会先 `Release` 自身旧值 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/capture/com_ptr.h"     // screen_capture.h 在 _WIN32 下已传递引入
```

```text
com_ptr.h
├── <d3d11.h>      （为使用方准备好 D3D11 接口声明；本模板自身不引用其中的类型）
└── <dxgi1_2.h>    （同上，提供 IDXGIOutputDuplication 等声明）
```

链接：无需额外库。头文件只包含接口声明，实际符号由使用方链接（`screen_capture.cpp` 用 `#pragma comment(lib, "d3d11.lib")` 与 `dxgi.lib`）。

<a id="3"></a>
## 3. 类型定义

```cpp
namespace CV::capture {

template<typename T>
struct ComPtr {
    T* ptr = nullptr;
    // ...
};

} // namespace CV::capture
```

| 成员 | 声明 | 说明 |
|---|---|---|
| `ptr` | `T* ptr = nullptr` | public 裸指针，唯一的存储 |

语义约束：

| 项 | 结果 |
|---|---|
| `ComPtr(const ComPtr&)` | `= delete` |
| `operator=(const ComPtr&)` | `= delete` |
| `ComPtr(ComPtr&&)` | `noexcept`，窃取指针并置空源 |
| `operator=(ComPtr&&)` | `noexcept`，自赋值检查后先释放旧值 |
| 隐式转换 | 无。不能从 `T*` 隐式构造，也不能隐式转成 `T*` |

<a id="4"></a>
## 4. API 参考

### 4.1 `ComPtr() = default`

默认构造，`ptr` 为 `nullptr`（成员初始化器保证）。

### 4.2 `~ComPtr()`

`if (ptr) ptr->Release();`。不置空 `ptr`（对象即将销毁，无意义）。异常规范：未标 `noexcept`，但 `Release` 实际不抛。

### 4.3 `ComPtr(ComPtr&& o) noexcept`

```cpp
ComPtr(ComPtr&& o) noexcept : ptr(o.ptr) { o.ptr = nullptr; }
```

移动后源为 `nullptr`，源析构不会重复释放。

### 4.4 `ComPtr& operator=(ComPtr&& o) noexcept`

```cpp
if (this != &o) {
    if (ptr) ptr->Release();
    ptr = o.ptr;
    o.ptr = nullptr;
}
return *this;
```

自赋值（`a = std::move(a)`）时什么都不做，`ptr` 保持不变。

### 4.5 `T** operator&()`

返回 `&ptr`，用于 COM 输出参数：

```cpp
hr = D3D11CreateDevice(..., &m_d3d_device, &feature_level, &m_d3d_context);
```

> ⚠️ 该重载会吞掉"取址"语义。需要真正的 `ComPtr*`（例如把 `ComPtr` 存进容器后再取元素地址）时，`&obj` 得到的是 `T**` 而非 `ComPtr**`。绕过办法：`const` 对象上不会选中本重载（本重载非 `const`），或写 `&obj.ptr`。

`screen_capture.cpp` 的 `QueryInterface` 处出现的 `reinterpret_cast<void**>(&m_d3d_device)` 正是依赖这个重载：`&m_d3d_device` 得 `ID3D11Device**`，再强转 `void**`。源码注释对此有说明。

### 4.6 `T* get() const` / `T* operator->() const`

均直接返回 `ptr`，不做空检查。`operator->()` 在 `ptr == nullptr` 时调用成员函数即解引用空指针。

`get()` 返回的是可写指针，调用方可 `get()->AddRef()` 或把它存下来并在 `ComPtr` 析构后继续使用，生命周期风险由调用方承担。

### 4.7 `explicit operator bool() const`

`return ptr != nullptr;`。必须显式转换，`if (ptr)` 与 `!ptr` 可用，`bool b = ptr;` 编译失败。

### 4.8 `void reset()`

```cpp
if (ptr) { ptr->Release(); ptr = nullptr; }
```

释放并置空，可重复调用。与 `Microsoft::WRL::ComPtr::Reset()` 的区别：本函数不能传入新指针，也不带"取址前先释放"的语义。

<a id="5"></a>
## 5. 行为详解

### 5.1 所有权规则

| 场景 | 正确写法 | 错误写法后果 |
|---|---|---|
| COM 工厂函数输出 | `hr = CreateXxx(..., &com);` | 写成 `CreateXxx(..., com.get())` → 收到的是已持有的旧指针，引用计数与释放次数不配平，泄漏 |
| `QueryInterface` 输出 | `iidl->QueryInterface(__uuidof(T), reinterpret_cast<void**>(&com));` | 若 `com` 原本非空，`QueryInterface` 直接覆盖 `ptr`，旧指针被丢弃造成泄漏。本类型无"赋值前置空"逻辑 |
| 手动 `Release` 过的指针 | 必须先 `com.reset()` 再重新获取 | 双重释放 |
| 需要转移持有 | `std::move` | 移动不 `AddRef`，语义正确 |

> ⚠️ 第二条是本类型最容易踩的坑：`ComPtr` 的 `operator&` 不做"取址前先释放"。微软 `WRL::ComPtr::AddressOf()` 会先 `Release` 旧值再返回地址，本类型不会。对已经持有接口的 `ComPtr` 再次用作输出参数会泄漏旧引用。`ScreenCapture` 的实践是四个成员在构造后到 `cleanup()` 之间只被赋值一次，因此未暴露此问题。

### 5.2 与裸指针混用

`ScreenCapture` 内部的 `MonitorData` 用的是裸 `IDXGIOutput*` 与 `IDXGIOutputDuplication*`，靠手工 `Release()` 与 `cleanup()` 配平，不放在 `ComPtr` 里。原因：`MonitorData` 存在 `std::vector<std::unique_ptr<MonitorData>>` 中且数量动态，`duplication` 在重初始化与切显示器时会被反复释放重建，`ComPtr` 的"取址不自动释放"特性反而容易写成泄漏。

因此同一模块内两种风格并存：设备级资源用 `ComPtr`，显示器级资源用裸指针加手工释放。

<a id="6"></a>
## 6. 完整示例

以下示例展示正确用法（未在本环境运行验证，需 Windows 与 `d3d11.lib`）：

```cpp
#include "CV/capture/com_ptr.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <cstdio>

#pragma comment(lib, "d3d11.lib")

int main() {
    CV::capture::ComPtr<ID3D11Device> device;
    CV::capture::ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL got{};

    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, 0, 0, nullptr, 0,
                                   D3D11_SDK_VERSION, &device, &got, &context);
    if (FAILED(hr) || !device) {
        std::printf("create failed: %ld\n", static_cast<long>(hr));
        return 1;
    }
    std::printf("feature level 0x%X\n", static_cast<unsigned>(got));

    CV::capture::ComPtr<IDXGIDevice> dxgi_device;
    hr = device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi_device));
    if (FAILED(hr)) return 1;

    CV::capture::ComPtr<IDXGIAdapter> adapter;
    hr = dxgi_device->GetAdapter(&adapter);          // GetAdapter 输出参数为 IDXGIAdapter**
    if (FAILED(hr)) return 1;

    CV::capture::ComPtr<IDXGIOutput> first_output;
    hr = adapter->EnumOutputs(0, &first_output);
    if (SUCCEEDED(hr) && first_output) {
        DXGI_OUTPUT_DESC desc{};
        first_output->GetDesc(&desc);
        std::printf("monitor attached=%d\n", desc.AttachedToDesktop ? 1 : 0);
    }

    CV::capture::ComPtr<IDXGIOutput> moved_into;
    moved_into = std::move(first_output);            // 所有权转移，first_output 变空
    std::printf("first_output is empty: %d\n", first_output ? 0 : 1);

    adapter.reset();                                 // 提前释放，析构不会重复释放
    return 0;                                        // device/context 在此自动 Release
}
```

要点：

| 要点 | 说明 |
|---|---|
| 输出参数直接写 `&com` | 依赖 `operator&` 重载 |
| 判空用 `if (com)` | `operator bool` 是 `explicit`，`!com` 也合法 |
| 转移所有权用 `std::move` | 不能拷贝 |
| `reset()` 可反复调用 | 置空后析构不再 `Release` |

<a id="7"></a>
## 7. 常见问题

**Q1：能不能 `ComPtr<ID3D11Device> d = someRawPtr;`？**
不能。没有从 `T*` 的构造函数，也没有隐式构造。要接管一个已 `AddRef` 的裸指针，只能直接赋给 public 成员 `d.ptr = someRawPtr;`，并确保此前 `d.ptr` 为空，否则旧值泄漏。

**Q2：`ComPtr` 能不能放进 `std::vector`？**
`std::vector<ComPtr<T>>` 可以移动不能拷贝。`push_back` 需 `std::move`，`resize`、初值列表等需要拷贝路径的用法会编译失败。`ScreenCapture` 因此选择 `std::vector<std::unique_ptr<MonitorData>>` 加裸指针。

**Q3：为什么 `&m_dxgi_device` 后面还要 `reinterpret_cast<void**>`？**
因为 `QueryInterface` 的第二个参数是 `void**`，而 `operator&` 返回 `T**`。C++ 里 `T**` 到 `void**` 不是隐式合法转换，必须强转。这是 COM 在 C++ 中的惯用写法，不是本类型的缺陷。

**Q4：`get()` 拿到的指针能 `Release` 吗？**
能，但不要。`get()` 不增加引用计数，你 `Release` 后 `ComPtr` 析构会再 `Release` 一次，造成过度释放。需要"额外一份引用"时写 `p->AddRef()` 再自行 `Release`。

**Q5：非 Windows 平台怎么办？**
本头在 `_WIN32` 外为空，`screen_capture.h` 与 `window_manager.h` 也依赖 Windows API。跨平台代码需自行加平台条件编译，`CV::capture` 命名空间在非 Windows 下不存在。

**Q6：为什么不用 `Microsoft::WRL::ComPtr` 或 `CComPtr`？**
仓库未引入 WRL/ATL 依赖。自实现版本没有 `CopyTo`、`As`、带参 `Reset`、`AddressOf` 等能力，够用且零额外头文件。需要这些能力时不要把本类型当等价替代品，语义差异见 §5.1。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 析构 `Release` 后不置空 | 对象已在销毁中，无实际影响；若 COM 实现的重入回调读取 `ptr`，读到的是悬空值 |
| `operator&` 无 `const` 版本 | 对 `const ComPtr` 取址得到 `ComPtr const*`（本重载不参与），与非常量对象行为不同，泛型代码需注意 |
