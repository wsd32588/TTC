#pragma once

#include <cstdint>
#include <memory_resource>
#include <vector>

struct Expr;

namespace eval {

struct EvalFrame {
    const Expr* node;
    bool operands_ready = false;
};

// 调用方可以跨表达式复用两个栈，同一时间只用于一次求值。
struct EvalContext {
    explicit EvalContext(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : work(resource), values(resource) {
        work.reserve(64);
        values.reserve(64);
    }

    void clear() noexcept {
        work.clear();
        values.clear();
    }

    std::pmr::vector<EvalFrame> work;
    std::pmr::vector<std::int64_t> values;
};

} // namespace eval
