/**
 * @file diagnostic.hpp
 * @brief 调试构建使用的错误码来源记录；发布构建退化为 std::error_code。
 *
 * @par 数据所有权
 * Diagnostic 值拥有 std::error_code 和 std::source_location；source_location
 * 只保存编译期文件名/位置元数据，不拥有外部字符串缓冲区。
 *
 * @par 与其他模块的关系
 * Result/CodeResult 的成功分支保存值，错误分支保存 CodeError；模块用各自
 * make_error_code 产生 error_code，第一次构造 Diagnostic 时记录位置，
 * TRY/TRY_VOID 仅移动已有错误，不重新记录来源。
 *
 * @par 设计约束
 * NDEBUG 下 CodeError 是 std::error_code，避免发布构建保存位置开销；
 * 比较 Diagnostic 时只比较 error_code，不比较来源位置。
 */

#pragma once

#include <ostream>
#include <source_location>
#include <string>
#include <system_error>

/**
 * @brief 错误码及其首次产生位置。
 * @invariant origin 指向首次构造 Diagnostic 的源码位置，后续移动/复制不改变它。
 * @note 位置信息只在 Debug 构建中通过 CodeError 保留；比较时忽略 origin。
 */
struct Diagnostic {
    std::error_code code;      ///< 错误码及类别。
    std::source_location origin; ///< 首次产生该错误的位置。

    Diagnostic(std::error_code ec,
               std::source_location loc = std::source_location::current()) noexcept
        : code(ec), origin(loc) {}

    /// 返回 error_code 的数值。
    int value() const noexcept { return code.value(); }
    /// 返回错误类别；类别名区分 parser、unsupported 等模块。
    const std::error_category& category() const noexcept { return code.category(); }
    /// 返回错误类别的文本消息（按需构造）。
    std::string message() const { return code.message(); }

    /// 追加诊断位置信息，不包含消息正文。
    std::ostream& write_origin(std::ostream& out) const {
        return out << "\n  TTC: " << origin.file_name() << ':' << origin.line()
                   << ':' << origin.column() << " in " << origin.function_name();
    }

    friend std::ostream& operator<<(std::ostream& out, const Diagnostic& error) {
        return error.write_origin(out << error.message());
    }

    /// 只比较错误码，忽略来源位置；兼容模块错误枚举和 std::errc。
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

/// 发布构建只保留 error_code；Debug 构建同时保留首次产生位置。
#ifdef NDEBUG
using CodeError = std::error_code;
#else
using CodeError = Diagnostic;
#endif
