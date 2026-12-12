#pragma once

#include <concepts>
#include <functional>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>

template <typename ErrorTag, typename T>
class [[nodiscard]] Result {
public:
    static constexpr Result Ok(T value) noexcept(std::is_nothrow_move_constructible_v<T>) {
        return Result(std::in_place_index<0>, std::move(value));
    }

    static constexpr Result Err(ErrorTag error) noexcept(std::is_nothrow_move_constructible_v<ErrorTag>) {
        return Result(std::move(error));
    }

    // 允许 return error 在不同的成功类型之间传递同一种错误。
    constexpr Result(ErrorTag error) noexcept(std::is_nothrow_move_constructible_v<ErrorTag>)
        : data_(std::in_place_index<1>, std::move(error)) {}

    static constexpr Result from_ptr(T ptr, ErrorTag err_on_null)
        noexcept(std::is_nothrow_move_constructible_v<ErrorTag>)
        requires std::is_pointer_v<T>
    {
        return ptr ? Ok(ptr) : Err(std::move(err_on_null));
    }

    template <typename Fn, typename... Args>
        requires std::invocable<Fn, Args...> &&
                 std::is_pointer_v<std::invoke_result_t<Fn, Args...>>
    static constexpr auto try_call(ErrorTag err_on_null, Fn&& fn, Args&&... args) {
        using Ret = std::invoke_result_t<Fn, Args...>;
        Ret ptr = std::invoke(std::forward<Fn>(fn), std::forward<Args>(args)...);
        return Result<ErrorTag, Ret>::from_ptr(ptr, std::move(err_on_null));
    }

    constexpr bool is_ok() const noexcept { return data_.index() == 0; }
    constexpr explicit operator bool() const noexcept { return is_ok(); }

    constexpr T& value() & noexcept { return std::get<0>(data_); }
    constexpr const T& value() const& noexcept { return std::get<0>(data_); }
    constexpr T&& value() && noexcept { return std::get<0>(std::move(data_)); }

    constexpr const ErrorTag& error() const& noexcept { return std::get<1>(data_); }
    constexpr ErrorTag&& error() && noexcept { return std::get<1>(std::move(data_)); }

private:
    constexpr Result(std::in_place_index_t<0>, T&& value)
        noexcept(std::is_nothrow_move_constructible_v<T>)
        : data_(std::in_place_index<0>, std::move(value)) {}

    std::variant<T, ErrorTag> data_;
};

// 各模块共用返回类型，错误的来源和含义由 error_code 的类别决定。
template <typename T>
using CodeResult = Result<std::error_code, T>;

// GNU 语句表达式允许宏在失败时从调用者返回，成功时产生一个值。
#if defined(__GNUC__) || defined(__clang__)
#define TRY(...)                                                          \
    __extension__ ({                                                      \
        auto&& ttc_try_result = (__VA_ARGS__);                            \
        if (!ttc_try_result.is_ok()) {                                    \
            return std::move(ttc_try_result).error();                     \
        }                                                                 \
        std::move(ttc_try_result).value();                                \
    })

#define TRY_PTR(ptr_expr, err_tag)                                        \
    __extension__ ({                                                      \
        auto ttc_try_ptr = (ptr_expr);                                    \
        if (ttc_try_ptr == nullptr) {                                     \
            return (err_tag);                                             \
        }                                                                 \
        ttc_try_ptr;                                                      \
    })
#endif
