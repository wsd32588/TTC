#pragma once

#include <string>
#include <system_error>
#include <type_traits>

// 每种枚举共享一个错误类别。只在最终报告错误时拼接文本。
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
