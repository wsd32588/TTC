/**
 * @file format.hpp
 * @brief 面向诊断输出的 std::format 包装、颜色/标签选择与无临时缓冲打印。
 *
 * @par 数据所有权
 * DiagnosticInfo 只保存非拥有的 string_view（编译期字面量）；format() 返回
 * 新 std::string，print()/println() 直接写入调用方提供的 std::ostream。
 *
 * @par 与其他模块的关系
 * DiagnosticKind 和 print_color 由 def/diagnostic_kind.def 的 X-Macro 展开；
 * CLI 根据诊断种类打印统一标签，颜色策略只影响 stderr 的终端输出。
 *
 * @par 设计约束
 * format/print 的格式串是编译期 std::format_string；use_color 每次读取环境变量，
 * 当前只允许在 stderr 为 tty 时启用颜色。输出流必须由调用方保持有效。
 */

#pragma once

#include <format>
#include <iterator>
#include <iostream>
#include <ostream>
#include <string>
#include <unistd.h>

namespace ttc {

struct DiagnosticInfo {
    std::string_view spelling; ///< 诊断标签文本，如 "error"。
    std::string_view color;    ///< ANSI 颜色序列；空表示无颜色。
};

/// 诊断类别；必须与 def/diagnostic_kind.def 的条目一一对应。
enum class DiagnosticKind : std::uint8_t {
#define DIAGNOSTIC(name, ...) name,
#include "def/diagnostic_kind.def"
#undef DIAGNOSTIC
};

inline constexpr DiagnosticInfo print_color[] = {
#define DIAGNOSTIC(name, spelling, color) \
    {spelling, color},
#include "def/diagnostic_kind.def"
#undef DIAGNOSTIC
};

/**
 * @brief 判断本次输出是否启用 ANSI 颜色。
 * @return out 是 std::cerr 且 stderr 为 tty；NO_COLOR 非空或 TERM 未设置/dumb 时返回 false。
 * @note 每次调用重新读取环境变量，不缓存结果。
 */
inline bool use_color(std::ostream& out) {
    const char* no_color = std::getenv("NO_COLOR");
    const char* term = std::getenv("TERM");
    return &out == &std::cerr && isatty(STDERR_FILENO)
        && !(no_color && *no_color) && term && std::string_view(term) != "dumb";
}

/// 使用 std::format 格式串生成新字符串；格式错误在编译期由 std::format_string 检查。
template<typename... Args>
[[nodiscard]] std::string format(
    std::format_string<Args...> fmt,
    Args&&... args
) {
    return std::vformat(fmt.get(), std::make_format_args(args...));
}

template<typename... Args>
void print(
    std::ostream& out,
    std::format_string<Args...> fmt,
    Args&&... args
) {
    // 直接写入流缓冲区，避免为格式化结果临时构造 std::string。
    std::vformat_to(
        std::ostreambuf_iterator<char>(out),
        fmt.get(),
        std::make_format_args(args...)
    );
}

template<typename... Args>
void println(
    std::ostream& out,
    std::format_string<Args...> fmt,
    Args&&... args
) {
    print(out, fmt, std::forward<Args>(args)...);
    out.put('\n');
}

/// 无参重载：只向 out 写入换行符。
inline void println(std::ostream& out) {
    out.put('\n');
}

/**
 * @brief 按诊断种类输出统一标签。
 * @return out 的引用，便于链式输出；颜色只作用于标签部分。
 * @pre kind 必须是 DiagnosticKind 的有效枚举项，print_color 与定义表长度一致。
 * @note 只根据 out 是否为 std::cerr 决定颜色，不修改 out 的格式标志。
 */
inline std::ostream& print_label(
    std::ostream& out,
    DiagnosticKind kind
) {
    const auto& info =
        print_color[static_cast<std::size_t>(kind)];
    if (!use_color(out)) {
        ttc::print(out, "{}: ", info.spelling);
        return out;
    }

    ttc::print(out, "{}{}:\x1b[0m ",
    info.color, info.spelling);

    return out;
}

} // namespace ttc
