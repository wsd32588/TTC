#pragma once

#include "ast/id.hpp"
#include "lib/integer_value.hpp"

#include <cstdint>
#include <memory_resource>
#include <vector>

namespace eval {

enum class EvalStep : std::uint8_t {
    Enter,
    AfterLhs,
    AfterRhs,
};

enum class EvalStage : std::uint8_t {
    Preprocessor,   // 预处理器
    Semantic,       // 语义
    Optimization,   // 优化
};

enum class EvalMode : std::uint8_t {
    Required,       // 必须求出值
    Opportunistic,  // 选择性求值，能求就求，不能就保留
};

enum class EvalReach : std::uint8_t {
    Always,         // 相对当前值入口一定会执行
    Conditional,    // 可能执行
    Never,          // 不可能执行
};

struct EvalFrame {
    ExprId node;
    EvalReach reach = EvalReach::Always;
    EvalStep step = EvalStep::Enter;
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
    std::pmr::vector<IntegerValue> values;
    EvalStage stage = EvalStage::Semantic;
    EvalMode mode = EvalMode::Required;
};

} // namespace eval
