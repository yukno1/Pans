#ifndef PANS_INCLUDE_PANS_UTILS_SYSTEM_UTILS_H
#define PANS_INCLUDE_PANS_UTILS_SYSTEM_UTILS_H

#include <pans/export.h>
#include <pans/types.h>

#include <chrono>

namespace pans {

[[nodiscard]] PANS_API std::chrono::steady_clock::duration GetElapsedTime() noexcept;

[[nodiscard]] PANS_API u64 GetFiberId() noexcept;

// 函数堆栈前几层是系统函数，skip可自定义跳过
[[nodiscard]] PANS_API std::string GetBacktrace(int size = 20, int skip = 1, const std::string& prefix = "");

}  // namespace pans

#endif  // PANS_INCLUDE_PANS_UTILS_SYSTEM_UTILS_H
