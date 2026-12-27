#pragma once

#include <cstdint>
#include <cassert>
#include <bit>
#include "lib/result.hpp"
#include "ir/id.hpp"
struct StackFrame {
    std::size_t frame_size{};
    std::size_t slot_count{};
    std::size_t result_count{};

    [[nodiscard]]
    std::int64_t result_offset(InstId id) const noexcept {
        assert(id.valid() && id.index < result_count);

        return -8 * (static_cast<std::int64_t>(slot_count) +
                    static_cast<std::int64_t>(id.index)
                    + 1);
    }

    std::int64_t slot_offset(SlotId id) const noexcept {
        assert(id.valid() && id.index < slot_count);

        return -8 * (static_cast<std::int64_t>(id.index) + 1);
    }

};

constexpr std::size_t align_up(
    std::size_t size,
    std::size_t alignment
) noexcept {
    
    return (size + alignment - 1) & ~(alignment - 1);
}

inline CodeResult<StackFrame> layout_frame(
    std::size_t slot_count,
    std::size_t result_count,
    std::size_t alignment
) noexcept {
    if (!std::has_single_bit(alignment)) {
        return std::make_error_code(std::errc::invalid_argument);
    }

    constexpr std::size_t slot_size = 8;
    constexpr std::size_t limit =
        std::numeric_limits<std::int32_t>::max();

    const auto max_frame = limit & ~(alignment - 1);
    const auto max_slots = max_frame/ slot_size;

    if (slot_count > max_slots ||
        result_count > max_slots - slot_count) {
        return std::make_error_code(std::errc::result_out_of_range);
    }

    const auto raw_size = (slot_count + result_count) * slot_size;
    if (result_count > max_frame / slot_size) {
        return std::make_error_code(std::errc::result_out_of_range);
    }

    const auto frame_size = align_up(raw_size, alignment);
    StackFrame res{
        .frame_size = frame_size,
        .slot_count = slot_count,
        .result_count = result_count
    };
    return CodeResult<StackFrame>::Ok(res);
}

