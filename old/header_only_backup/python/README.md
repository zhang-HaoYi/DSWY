# Python模块

C++库中用于管理Python UV包管理器、虚拟环境和后台服务的模块。

## 文件说明

### 基础模块
- **uv.h** - UV包管理器的C++封装
- **venv.h** - 虚拟环境管理的C++封装
- **python.h** - Python环境管理的C++封装
- **script_manager.h** - Python脚本管理的C++封装

### 后台服务模块
- **types.h** - 定义基础类型和数据结构
- **communication_manager.h** - 通信管理器，处理C++与Python脚本间的通信
- **script_process_manager.h** - 脚本进程管理器，管理Python脚本的生命周期
- **service_manager.h** - 服务管理器，管理后台服务的生命周期
- **monitor.h** - 监控器，监控服务和脚本的状态
- **command_processor.h** - 命令处理器，处理命令的解析和执行
- **error_handler.h** - 错误处理器，处理系统运行中的错误
- **resource_manager.h** - 资源管理器，管理系统资源

## 功能

### 基础功能

#### uv.h
- `python::set_uv_path(path)` - 设置uv.exe的路径
- `python::uv(cmd)` - 执行UV命令

#### venv.h
- `python::set_venv(venv_path, python_path = "")` - 创建虚拟环境
- `python::delete_venv()` - 删除虚拟环境
- `python::venv_exist()` - 检查虚拟环境是否存在

#### python.h
- `python::set_python(python_path)` - 设置Python环境路径
- `python::check_python()` - 检查Python环境是否正常
- `python::python_run(py_path)` - 单次无交互Python文件调用

### 后台服务功能

#### service_manager.h
- `ServiceManager::initialize()` - 初始化服务
- `ServiceManager::start()` - 启动服务
- `ServiceManager::stop()` - 停止服务
- `ServiceManager::restart()` - 重启服务
- `ServiceManager::send_command()` - 发送命令到Python脚本
- `ServiceManager::receive_response()` - 接收Python脚本的响应

#### script_process_manager.h
- `ScriptProcessManager::create_script()` - 创建Python脚本进程
- `ScriptProcessManager::stop_script()` - 停止Python脚本进程
- `ScriptProcessManager::restart_script()` - 重启Python脚本进程
- `ScriptProcessManager::is_script_running()` - 检查脚本是否运行

#### communication_manager.h
- `CommunicationManager::initialize()` - 初始化通信管理器
- `CommunicationManager::start()` - 启动通信
- `CommunicationManager::stop()` - 停止通信
- `CommunicationManager::send_command()` - 发送命令
- `CommunicationManager::receive_response()` - 接收响应

#### monitor.h
- `Monitor::start_monitoring()` - 开始监控
- `Monitor::stop_monitoring()` - 停止监控
- `Monitor::get_service_status()` - 获取服务状态
- `Monitor::get_script_status()` - 获取脚本状态
- `Monitor::get_resource_usage()` - 获取资源使用情况

## 使用示例

### 基础功能示例

```cpp
#include "python.h"

void python_test_main() {
    print(MES::_inf, "<python_test_main> Python环境测试");

    // 设置Python路径
    python::set_python("E:\\Environment\\python\\python-3.12.7\\python.exe");

    // 检查Python环境
    if (python::check_python()) {
        print(MES::_inf, "<python_test_main> Python环境正常");
    }

    // 运行Python脚本
    std::string result = python::python_run("path\\to\\script.py");
    print(MES::_inf, "<python_test_main> 脚本执行结果: " + result);
}
```

### 后台服务示例

```cpp
#include "service_manager.h"
#include "monitor.h"

void python_service_test() {
    print(MES::_inf, "<python_service_test> 启动Python后台服务");

    // 创建服务管理器
    python::ServiceManager service;

    // 初始化服务
    service.initialize(
        "E:\\Environment\\python\\python-3.12.7\\python.exe",
        "path\\to\\script.py",
        {"arg1", "arg2"}
    );

    // 启动服务
    if (service.start()) {
        print(MES::_inf, "<python_service_test> 服务启动成功");

        // 创建监控器
        python::Monitor monitor(service);
        monitor.start_monitoring();

        // 发送命令
        service.send_command("execute", "{\"function\": \"add\", \"args\": [1, 2]}");

        // 接收响应
        std::string response = service.receive_response();
        print(MES::_inf, "<python_service_test> 收到响应: " + response);

        // 停止服务
        service.stop();
    } else {
        print(MES::_err, "<python_service_test> 服务启动失败");
    }
}
```

## 依赖

- UV (https://github.com/astral-sh/uv) - 用于虚拟环境管理
- Python 3.x - 运行Python脚本
- nlohmann/json - 用于JSON消息解析
- ProcessPipeUnified - 用于进程间通信

## 跨平台兼容性

> **适配日期**：2026-05-02  
> **适配状态**：✅ 已完成

| 平台 | 状态 | 说明 |
|------|------|------|
| Windows | ✅ 已验证 | 编译通过 |
| Linux | ✅ 已适配 | 使用 POSIX API |

**已适配内容**：
- 虚拟环境路径：Windows `Scripts\python.exe`，Linux `bin/python`
- 删除命令：Windows `rm -r -fo`，Linux `rm -rf`
- 进程 ID 类型：Windows `DWORD`，Linux `pid_t`

## 注意事项

- 路径使用双反斜杠 `\\` 或正斜杠 `/`
- 在执行虚拟环境操作前需要先设置UV路径
- 后台服务模块需要Python脚本支持通信协议
- 确保Python脚本能够处理JSON格式的命令和响应