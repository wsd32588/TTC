/**
 * @file language.hpp
 * @brief 源语言模式及按文件扩展名检测语言的简单规则。
 *
 * @par 数据所有权
 * Language 是普通枚举值；detect_language 只借用 path，不保存其存储。
 *
 * @par 与其他模块的关系
 * TranslationUnit 和 Parser/Preprocessor 用 Language 决定关键字等词法行为；
 * 本文件不做文件存在性检查，也不解析路径。
 */

#pragma once

#include <cstdint>
#include <string_view>

enum class Language : std::uint8_t {
    C,   ///< C 模式。
    CXX, ///< C++ 模式。
};

/// 按路径后缀检测语言：`.cpp/.cc/.cxx/.C` 为 CXX，其余（包括无后缀）为 C。
/// 匹配区分大小写，不访问文件系统。
constexpr Language detect_language (
    std::string_view path
) noexcept{
    if (path.ends_with(".cpp") ||
        path.ends_with(".cc") ||
        path.ends_with(".cxx") ||
        path.ends_with(".C")) {
        return Language::CXX;
    }

    return Language::C;
}
