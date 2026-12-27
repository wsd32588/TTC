#pragma once

#include <ostream>
#include <source_location>
#include <string>
#include <system_error>

// 位置属于第一次产生错误的地方。TRY 和 return result.error() 只复制已有记录。
struct Diagnostic {
    std::error_code code;
    std::source_location origin;

    Diagnostic(std::error_code ec,
               std::source_location loc = std::source_location::current()) noexcept
        : code(ec), origin(loc) {}

    int value() const noexcept { return code.value(); }
    const std::error_category& category() const noexcept { return code.category(); }
    std::string message() const { return code.message(); }

    std::ostream& write_origin(std::ostream& out) const {
        return out << "\n  TTC: " << origin.file_name() << ':' << origin.line()
                   << ':' << origin.column() << " in " << origin.function_name();
    }

    friend std::ostream& operator<<(std::ostream& out, const Diagnostic& error) {
        return error.write_origin(out << error.message());
    }

    // 比较错误时忽略报告位置，兼容模块错误枚举和 std::errc。
    friend bool operator==(const Diagnostic& a, const Diagnostic& b) noexcept {
        return a.code == b.code;
    }
    friend bool operator==(const Diagnostic& a, std::error_code b) noexcept {
        return a.code == b;
    }
    friend bool operator==(const Diagnostic& a, std::error_condition b) noexcept {
        return a.code == b;
    }
};

#ifdef NDEBUG
using CodeError = std::error_code;
#else
using CodeError = Diagnostic;
#endif
