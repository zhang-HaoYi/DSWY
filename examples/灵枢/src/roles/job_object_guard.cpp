#include "roles/job_object_guard.h"

namespace lingshu {

bool JobObjectGuard::create(std::string* error) {
  reset();
  error_.clear();
#ifdef _WIN32
  HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
  if (job == nullptr) {
    error_ = "CreateJobObjectW failed: " + std::to_string(::GetLastError());
    if (error) *error = error_;
    return false;
  }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION info = {};
  info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!::SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                 &info, sizeof(info))) {
    error_ = "SetInformationJobObject(KILL_ON_JOB_CLOSE) failed: " +
             std::to_string(::GetLastError());
    ::CloseHandle(job);
    if (error) *error = error_;
    return false;
  }
  job_ = job;
  return true;
#else
  error_ = "Job Object is Windows-only";
  if (error) *error = error_;
  return false;
#endif
}

bool JobObjectGuard::assign(void* native_handle, std::string* error) {
  error_.clear();
#ifdef _WIN32
  if (job_ == nullptr || native_handle == nullptr) {
    error_ = "invalid job or process handle";
    if (error) *error = error_;
    return false;
  }
  if (!::AssignProcessToJobObject(job_, static_cast<HANDLE>(native_handle))) {
    error_ = "AssignProcessToJobObject failed: " +
             std::to_string(::GetLastError());
    if (error) *error = error_;
    return false;
  }
  return true;
#else
  (void)native_handle;
  error_ = "Job Object is Windows-only";
  if (error) *error = error_;
  return false;
#endif
}

void JobObjectGuard::reset() {
#ifdef _WIN32
  if (job_ != nullptr) {
    ::CloseHandle(job_);
    job_ = nullptr;
  }
#endif
  error_.clear();
}

}  // namespace lingshu
