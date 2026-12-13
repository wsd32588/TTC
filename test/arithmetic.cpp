#include "eval/arithmetic.hpp"

#include <cstdint>
#include <iostream>
#include <limits>
#include <type_traits>

namespace {
int checks = 0;
int failures = 0;

// 用更宽的类型独立计算期望值，避免在测试中复用被测的溢出判断。
template<class T>
using Wide = std::conditional_t<std::is_signed_v<T>, __int128_t, __uint128_t>;

template<class T>
void check(T x, char op, T y, CodeResult<T> actual, Wide<T> expected,
           EvalError error = {}) {
    ++checks;
    if (expected < std::numeric_limits<T>::min() || expected > std::numeric_limits<T>::max()) {
        error = EvalError::Overflow;
    }
    if (error == EvalError{} ? (actual && actual.value() == expected)
                             : (!actual && actual.error() == make_error_code(error))) {
        return;
    }
    if (++failures > 10) return;
    std::cerr << (std::is_signed_v<T> ? "int" : "uint") << sizeof(T) * 8
              << " (" << +x << ' ' << op << ' ' << +y << ") expected ";
    if (error == EvalError{}) std::cerr << +static_cast<T>(expected);
    else std::cerr << make_error_code(error);
    std::cerr << ", got ";
    if (actual) std::cerr << +actual.value();
    else std::cerr << actual.error();
    std::cerr << '\n';
}

template<class T>
void check_pair(T x, T y) {
    const Wide<T> a = x, b = y;
    check(x, '+', y, eval::add(x, y), a + b);
    if (std::is_unsigned_v<T> && a < b) {
        check(x, '-', y, eval::sub(x, y), 0, EvalError::Overflow);
    } else {
        check(x, '-', y, eval::sub(x, y), a - b);
    }
    check(x, '*', y, eval::mul(x, y), a * b);
    if (b == 0) {
        check(x, '/', y, eval::div(x, y), 0, EvalError::DivisionByZero);
        check(x, '%', y, eval::mod(x, y), 0, EvalError::DivisionByZero);
        return;
    }
    check(x, '/', y, eval::div(x, y), a / b);
    // 商无法表示时，即使数学上的余数为零，取模也应报告溢出。
    const bool overflow = a / b > std::numeric_limits<T>::max();
    check(x, '%', y, eval::mod(x, y), a % b, overflow ? EvalError::Overflow : EvalError{});
}

template<class T>
void unsigned_boundaries() {
    constexpr T m = std::numeric_limits<T>::max();
    constexpr T values[] = {0, 1, 2, 3, 7, 8, 15, 16, m / 3, m / 3 + 1,
                            m / 2, m / 2 + 1, m / 2 + 2, m - 2, m - 1, m};
    for (T x : values) {
        for (T y : values) check_pair(x, y);
    }
}
} // namespace

int main() {
    // 循环计数器必须比 uint8_t 宽，否则 255 加一会回到零。
    for (int x = 0; x <= UINT8_MAX; ++x) {
        for (int y = 0; y <= UINT8_MAX; ++y) {
            check_pair(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y));
        }
    }
    unsigned_boundaries<std::uint16_t>();
    unsigned_boundaries<std::uint32_t>();
    unsigned_boundaries<std::uint64_t>();

    using I = std::int64_t;
    constexpr I values[] = {INT64_MIN, INT64_MIN + 1, -3, -2, -1, 0, 1, 2, 3,
                            INT64_MAX - 1, INT64_MAX};
    for (I x : values) {
        for (I y : values) check_pair(x, y);
        check(I{0}, '-', x, eval::neg(x), -Wide<I>{x});
    }
    std::cout << checks << " arithmetic checks, " << failures << " failures\n";
    return failures != 0;
}
