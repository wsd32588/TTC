#pragma once

#include <memory>
#include <memory_resource>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

// 指针和视图在 Arena 销毁前保持有效。Arena 销毁时统一释放存储。
class Arena {
public:
    template <class T, class... Args>
    [[nodiscard]] T* make(Args&&... args) {
        static_assert(std::is_trivially_destructible_v<T>, "Arena does not run destructors");
        auto* value = std::pmr::polymorphic_allocator<T>{&storage_}.allocate(1);
        return std::construct_at(value, std::forward<Args>(args)...);
    }

    // 拷贝元素本身。元素中的指针或视图仍引用原来的数据。
    template <class T>
    [[nodiscard]] std::span<const T> copy_span(std::span<const T> values) {
        static_assert(std::is_trivially_destructible_v<T>, "Arena does not run destructors");
        if (values.empty()) {
            return {};
        }

        auto* copy = std::pmr::polymorphic_allocator<T>{&storage_}.allocate(values.size());
        std::uninitialized_copy(values.begin(), values.end(), copy);
        return {copy, values.size()};
    }

    [[nodiscard]] std::string_view copy_string(std::string_view text) {
        const auto copy = copy_span(std::span<const char>{text.data(), text.size()});
        return {copy.data(), copy.size()};
    }

private:
    std::pmr::monotonic_buffer_resource storage_;
};
