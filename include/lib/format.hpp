#pragma once

#include <format>
#include <iterator>
#include <iostream>
#include <ostream>
#include <string>
#include <unistd.h>

namespace ttc {

struct DiagnosticInfo {
    std::string_view spelling;
    std::string_view color;
};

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

inline bool use_color(std::ostream& out) {
    const char* no_color = std::getenv("NO_COLOR");
    const char* term = std::getenv("TERM");
    return &out == &std::cerr && isatty(STDERR_FILENO)
        && !(no_color && *no_color) && term && std::string_view(term) != "dumb";
}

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
    // 直接写入流缓冲区，零临时 std::string 堆分配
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

// 顺手补一个无参重载，方便直接 ttc::println(out) 换行
inline void println(std::ostream& out) {
    out.put('\n');
}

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
