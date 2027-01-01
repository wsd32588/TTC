/**
 * @file arena.hpp
 * @brief Parser 生存期的单调分配器，用于保存只读、可平凡析构的临时对象。
 *
 * @par 数据所有权
 * Arena 持有 std::pmr::monotonic_buffer_resource；由 make/copy_span/copy_string
 * 得到的指针或 view 归 Arena 所有。Arena 析构时统一释放全部存储，不执行
 * 元素析构函数。
 *
 * @par 使用寿命
 * 成功返回的指针、span、string_view 在 Arena 析构前保持有效；Arena 析构后
 * 全部失效。Arena 不提供释放单个对象或回收空间的接口。
 *
 * @par 设计约束
 * make/copy_span 只接受平凡析构类型；copy_span 对元素做浅拷贝，元素内部的
 * 指针和 view 仍引用原来的对象，不会随 Arena 自动重定位。
 */

#pragma once

#include <memory>
#include <memory_resource>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

/**
 * @brief 只增不减的 pmr 存储区。
 * @invariant Arena 存活期间所有返回的指针/view 有效；析构后全部失效。
 * @note 适用于预处理器宏表、合成字符串等 Parser 短生命周期数据；
 *       不要把需要析构、需要单独释放或可能逃逸出 Parser 的对象放入 Arena。
 */
class Arena {
public:
    /**
     * @brief 在 Arena 中构造一个对象。
     * @return 指向新对象的指针；若分配失败，底层 pmr 分配器按异常策略失败。
     * @pre T 可平凡析构；参数应能构造 T。
     * @post 对象只由 Arena 管理，不会调用 T 的析构函数。
     * @par Complexity
     * 均摊 O(1)（单调资源分配）；实际取决于底层 memory_resource。
     */
    template <class T, class... Args>
    [[nodiscard]] T* make(Args&&... args) {
        static_assert(std::is_trivially_destructible_v<T>, "Arena does not run destructors");
        auto* value = std::pmr::polymorphic_allocator<T>{&storage_}.allocate(1);
        return std::construct_at(value, std::forward<Args>(args)...);
    }

    /**
     * @brief 把一串元素复制到 Arena。
     * @return 指向新数组的只读 span；空输入返回空 span。
     * @post 只复制元素值；元素内部的指针/view 仍指向原来的数据。
     * @warning 浅拷贝不会延长元素内部引用的生命周期。
     * @par Complexity
     * O(values.size()) 次复制（空输入 O(1)）。
     */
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

    /**
     * @brief 复制字节串并返回借用 Arena 的 string_view。
     * @return 指向 Arena 内拷贝的 view；空字符串返回空 view。
     * @post 返回 view 的生命周期不超过 Arena 的生命周期。
     */
    [[nodiscard]] std::string_view copy_string(std::string_view text) {
        const auto copy = copy_span(std::span<const char>{text.data(), text.size()});
        return {copy.data(), copy.size()};
    }

private:
    std::pmr::monotonic_buffer_resource storage_; ///< 统一持有并释放本 Arena 的内存。
};
