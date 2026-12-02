#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <sstream>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <dbghelp.h>
#include <windows.h>

#include <limits>
#include <mutex>

#else
#include <cxxabi.h>
// sudo apt update & sudo apt install libdw-dev
#include <elfutils/libdwfl.h>
#include <execinfo.h>
#include <unistd.h>
#endif

#include <pans/utils/system_utils.h>

namespace pans {

std::chrono::steady_clock::duration GetElapsedTime() noexcept
{
    static const auto START_TIME = std::chrono::steady_clock::now();
    return std::chrono::steady_clock::now() - START_TIME;
}

u64 GetFiberId() noexcept
{
    return 0;
}

namespace {

#if defined(_WIN32)

std::mutex& GetDbgHelpMutex()
{
    static std::mutex mutex;
    return mutex;
}

class DbgHelpContext final {
public:
    DbgHelpContext() : m_process(GetCurrentProcess())
    {
        // SymGetOptions 读取当前的符号选项
        // SYMOPT_DEFERRED_LOADS：延迟加载/惰性加载
        // SYMOPT_LOAD_LINES：加载行号信息，把地址映射到源代码
        // SYMOPT_UNDNAME：对c++符号进行反修饰
        SymSetOptions(SymGetOptions() | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
        m_initialized = SymInitialize(m_process, nullptr, TRUE) == TRUE;
    }

    ~DbgHelpContext()
    {
        if (m_initialized) {
            SymCleanup(m_process);
        }
    }

    DbgHelpContext(const DbgHelpContext&) = delete;
    DbgHelpContext& operator=(const DbgHelpContext&) = delete;

    [[nodiscard]] HANDLE process() const noexcept
    {
        return m_process;
    }

    [[nodiscard]] bool initialized() const noexcept
    {
        return m_initialized;
    }

private:
    HANDLE m_process;
    bool m_initialized{false};
};

DbgHelpContext& GetDbgHelpContext()
{
    static DbgHelpContext context;
    return context;
}

// frame：每层的函数地址
void WriteWindowsFrame(std::ostringstream& stream, const DbgHelpContext& context, void* frame, bool is_return_address)
{
    auto address = static_cast<DWORD64>(reinterpret_cast<std::uintptr_t>(frame));
    // 通过调用栈回溯拿到的地址通常是调用指令的下一条指令的地址
    if (is_return_address && address > 0) {
        --address;
    }

    bool symbol_found = false;
    if (context.initialized()) {
        SYMBOL_INFO_PACKAGE symbol_package{};
        symbol_package.si.SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol_package.si.MaxNameLen = MAX_SYM_NAME;

        DWORD64 displacement = 0;
        if (SymFromAddr(context.process(), address, &displacement, &symbol_package.si) == TRUE) {
            stream << symbol_package.si.Name;
            if (displacement != 0) {
                stream << "+0x" << std::hex << displacement << std::dec;
            }
            symbol_found = true;
        }
    }
    if (!symbol_found) {
        stream << "0x" << std::hex << address << std::dec;
    }

    if (context.initialized()) {
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD displacement = 0;
        if (SymGetLineFromAddr64(context.process(), address, &displacement, &line) == TRUE &&
            line.FileName != nullptr) {
            stream << " at " << line.FileName << ':' << line.LineNumber;
        }
    }
}

#else

struct FreeDeleter final {
    void operator()(void* ptr) const noexcept
    {
        std::free(ptr);
    }
};

struct DwflDeleter final {
    void operator()(Dwfl* dwfl) const noexcept
    {
        dwfl_end(dwfl);
    }
};

const Dwfl_Callbacks DWFL_CALLBACKS{
    dwfl_linux_proc_find_elf,
    dwfl_standard_find_debuginfo,
    nullptr,
    nullptr,
};

class SourceLocationParser final {
public:
    SourceLocationParser() : m_dwfl(dwfl_begin(&DWFL_CALLBACKS))
    {
        if (!m_dwfl || dwfl_linux_proc_report(m_dwfl.get(), getpid()) ||
            dwfl_report_end(m_dwfl.get(), nullptr, nullptr)) {
            m_dwfl.reset();
        }
    }

    [[nodiscard]] std::string parse(void* frame, bool is_return_address) const
    {
        if (!m_dwfl) {
            return {};
        }
        auto address = static_cast<Dwarf_Addr>(reinterpret_cast<std::uintptr_t>(frame));
        if (is_return_address && address > 0) {
            --address;
        }

        Dwfl_Line* line = dwfl_getsrc(m_dwfl.get(), address);
        if (line == nullptr) {
            return {};
        }

        int line_number = 0;
        const char* file_name = dwfl_lineinfo(line, nullptr, &line_number, nullptr, nullptr, nullptr);
        if (file_name == nullptr || line_number <= 0) {
            return {};
        }
        return std::string(file_name) + ':' + std::to_string(line_number);
    }

private:
    std::unique_ptr<Dwfl, DwflDeleter> m_dwfl;
};

// 提取修饰过的c++名字，然后反修饰。
//
// backtrace从地址拿到的符号格式：模块名(符号名+偏移)[地址]
std::string DemangleBacktraceSymbol(const char* symbol)
{
    const std::string_view text(symbol == nullptr ? "" : symbol);
    const auto name_begin = text.find('(');
    if (name_begin == std::string_view::npos) {
        return std::string(text);
    }

    const auto mangled_begin = name_begin + 1;
    auto name_end = text.find('+', mangled_begin);
    if (name_end == std::string_view::npos) {
        name_end = text.find(')', mangled_begin);
    }

    if (name_end == std::string_view::npos || name_end == mangled_begin) {
        return std::string(text);
    }

    const std::string mangled_name(text.substr(mangled_begin, name_end - mangled_begin));
    int status = 0;
    std::unique_ptr<char, FreeDeleter> demangled_name(
        abi::__cxa_demangle(mangled_name.c_str(), nullptr, nullptr, &status));
    if (status == 0 && demangled_name) {
        return demangled_name.get();
    }
    // C 函数名不需要 demangle
    return mangled_name;
}

#endif

}  // namespace

std::string GetBacktrace(int size, int skip, const std::string& prefix)
{
    if (size <= 0) {
        return {};
    }

#if defined(_WIN32)
    const int capture_size = std::min(size, static_cast<int>(std::numeric_limits<USHORT>::max()));
    std::vector<void*> frames(static_cast<std::size_t>(capture_size));
    const int frame_count =
        static_cast<int>(CaptureStackBackTrace(0, static_cast<DWORD>(frames.size()), frames.data(), nullptr));
    if (frame_count <= 0) {
        return {};
    }

    std::ostringstream stream;
    const int first_frame = std::clamp(skip, 0, frame_count);
    std::lock_guard<std::mutex> lock(GetDbgHelpMutex());
    const DbgHelpContext& context = GetDbgHelpContext();
    for (int i = first_frame; i < frame_count; ++i) {
        stream << prefix << "#" << i - first_frame << " ";
        WriteWindowsFrame(stream, context, frames[i], i > 0);
        stream << '\n';
    }
    return stream.str();
#else

    std::vector<void*> frames(static_cast<std::size_t>(size));
    const int frame_count = ::backtrace(frames.data(), size);
    if (frame_count <= 0) {
        return {};
    }

    std::unique_ptr<char*, FreeDeleter> symbols(::backtrace_symbols(frames.data(), frame_count));
    if (!symbols) {
        return {};
    }

    std::ostringstream stream;
    const SourceLocationParser source_location_parser;
    // 限制skip，可能是非法范围
    const int first_frame = std::clamp(skip, 0, frame_count);
    for (int i = first_frame; i < frame_count; ++i) {
        stream << prefix << "#" << i - first_frame << " " << DemangleBacktraceSymbol(symbols.get()[i]);
        const std::string source_location = source_location_parser.parse(frames[i], i > 0);
        if (!source_location.empty()) {
            stream << " at " << source_location;
        }
        stream << '\n';
    }
    return stream.str();
#endif
}

}  // namespace pans
