/**
 * @file unsupported.hpp
 * @brief 将“尚未支持的枚举项”包装成统一 error_code 的模板。
 *
 * @par 数据所有权
 * 返回的 error_code 引用函数内静态 Category；类别对象生命周期为整个进程。
 * message() 只在报告错误时按需构造 std::string。
 *
 * @par 与其他模块的关系
 * Parser 等模块用枚举项（如 TokenKind/IROpcode）表示未支持语法/指令；
 * 若该枚举有 token_spelling 重载，错误文本会附带对应拼写。
 *
 * @par 设计约束
 * 枚举底层宽度必须小于 int，error_code 值使用 item+1 以保留 0 表示成功；
 * default_error_condition 统一映射到 std::errc::not_supported。
 */

#pragma once

#include <string>
#include <system_error>
#include <type_traits>

/**
 * @brief 把枚举项转换为“unsupported”类别的 error_code。
 * @tparam E 底层宽度小于 int 的枚举类型。
 * @param item 未支持的枚举项。
 * @return error_code，category 名为 "unsupported"；message() 返回 "<枚举名> is not supported"，
 *         若该枚举有非空 token_spelling 重载则附带 " ('拼写')"。
 * @pre E 必须有可用的 enum_name（或由模块提供的同名重载）；item 的底层值可安全 +1。
 * @note 枚举第 0 项也能表达错误，因为存储值偏移为 item+1；本函数不修改任何全局状态。
 */
template<class E>
    requires std::is_enum_v<E> && (sizeof(E) < sizeof(int))
[[nodiscard]] std::error_code unsupported(E item) noexcept {
    using Index = std::make_unsigned_t<std::underlying_type_t<E>>;
    struct Category final : std::error_category {
        const char* name() const noexcept override { return "unsupported"; }

        std::error_condition default_error_condition(int) const noexcept override {
            return std::errc::not_supported;
        }

        std::string message(int value) const override {
            const auto op = static_cast<E>(value - 1);
            std::string text(enum_name(op));
            if constexpr (requires { token_spelling(op); }) {
                const auto spelling = token_spelling(op);
                if (!spelling.empty()) {
                    text.append(" ('").append(spelling).append("')");
                }
            }
            return text + " is not supported";
        }
    };
    static const Category category;
    // error_code 的 0 表示成功，枚举的第 0 项也要能报错。
    return {static_cast<Index>(item) + 1, category};
}
