#pragma once

#include "ir/function.hpp"

#include <memory_resource>
#include <span>
#include <utility>
#include <vector>

class IRModule {
public:
    explicit IRModule(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) : functions_(mr) {}

    [[nodiscard]] std::span<const IRFunction> functions() const noexcept {
        return functions_;
    }

    [[nodiscard]] std::span<IRFunction> functions() noexcept {
        return functions_;
    }

    void add_function(IRFunction&& function) {
        functions_.push_back(std::move(function));
    }

private:
    std::pmr::vector<IRFunction> functions_;
};
