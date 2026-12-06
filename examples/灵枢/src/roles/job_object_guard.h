#ifndef LINGSHU_ROLES_JOB_OBJECT_GUARD_H_
#define LINGSHU_ROLES_JOB_OBJECT_GUARD_H_

// Windows Job Object 收管辅助：--run 进程被外部强杀（如 Stop-Process -Force）或
// 异常崩溃时，栈不会展开，cleanup lambda 与 CleanupGuard 都不会执行；此时由
// OS 在最后一个 Job 句柄关闭时按 JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 自动终止
// 收管进 Job 的 llama-server 子进程，避免留下孤儿进程与死 PID 注册表条目。
//
// 只收管本次 --run 通过 LlamaServer 亲自启动的进程（由调用方传入该进程的原生
// HANDLE），绝不扫描、收管或终止 8765/8081/8082 上用户自有的实例（C6）。

#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace lingshu {

// RAII 包裹一个 Windows Job Object。构造失败时 valid() 返回 false，assign()
// 与析构都安全空转，调用方保留原有 cleanup 强杀路径作为回退。
class JobObjectGuard {
 public:
  JobObjectGuard() = default;
  ~JobObjectGuard() { reset(); }

  JobObjectGuard(const JobObjectGuard&) = delete;
  JobObjectGuard& operator=(const JobObjectGuard&) = delete;

  // 创建带 KILL_ON_JOB_CLOSE 的 Job Object；成功返回 true。失败不抛异常，
  // 错误内容经 error() 暴露给调用方打日志。可重复调用（先释放旧句柄）。
  bool create(std::string* error = nullptr);

  // 把一个进程收管进本 Job。native_handle 必须是本次自己启动的进程的 HANDLE；
  // 失败只记录 error 并返回 false，绝不终止或干预该进程（回退靠原 cleanup）。
  bool assign(void* native_handle, std::string* error = nullptr);

  bool valid() const { return job_ != nullptr; }
  const std::string& error() const { return error_; }

#ifdef _WIN32
  // 返回底层 Job 句柄供测试回读 LimitFlags；句柄所有权仍归本对象，调用方不得关闭。
  HANDLE native_handle() const { return job_; }
#endif

  // 关闭句柄：进程仍在 Job 中时，关闭最后一个句柄触发 OS 收割（正常退出时
  // cleanup 已显式 srv.stop()，此时无子进程可杀）。
  void reset();

 private:
#ifdef _WIN32
  HANDLE job_ = nullptr;
#else
  void* job_ = nullptr;
#endif
  std::string error_;
};

}  // namespace lingshu

#endif  // LINGSHU_ROLES_JOB_OBJECT_GUARD_H_
