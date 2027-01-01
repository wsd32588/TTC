/**
 * @file indexed_vector.hpp
 * @brief 只追加、按强类型 Id 索引的连续容器。
 *
 * @par 数据所有权
 * IndexedVector 自身持有 std::pmr::vector<T>，构造时注入 memory_resource。
 * Id 只表示本容器内的下标，不编码容器身份；同一个 Id 不能跨表使用。
 *
 * @par 设计约束
 * - 编号只追加、不复用，Id::invalid 保留给无效值；append 失败不写入元素。
 * - 元素地址、引用和 span 在后续 append 触发扩容后失效；需要跨扩容保存时保存 Id。
 * - 容器不保存反向索引，也不检查元素之间或元素与外部的语义关系。
 */

#pragma once

#include <cassert>
#include <cstddef>
#include <memory_resource>
#include <span>
#include <utility>
#include <vector>

/**
 * @brief 只追加、编号不复用的连续表，是 AST/IR 各表的通用存储底层。
 * @tparam T 元素类型。
 * @tparam Id 强类型编号，需提供 static constexpr invalid、成员 index 和 valid()。
 * @invariant values_.size() <= Id::invalid；已存在编号恰好是 [0, size())。
 * @note 编号在扩容后保持有效；get/operator[]/values 返回的地址或 span 不具备
 *       这种稳定性，下一次 append 之后应重新获取。
 */
template<class T, class Id>
class IndexedVector {
public:
    explicit IndexedVector(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) : values_(mr) {}

    /// 返回下一个可用编号；编号空间耗尽时返回无效 Id。
    [[nodiscard]] Id next_id() const noexcept {
        // 留出无效编号，先检查再缩窄。
        if (size() >= Id::invalid) {
            return {};
        }
        return Id{static_cast<decltype(Id::index)>(size())};
    }

    /**
     * @brief 在表尾追加一个元素。
     * @return 成功返回新编号；编号耗尽时返回无效 Id，元素不被写入。
     * @post 成功时 size() 增加 1；已有 Id 不变，已有指针/引用/span 可能失效。
     * @par Complexity
     * 均摊 O(1)（底层 vector 扩容时该次操作为线性复制）。
     */
    [[nodiscard]] Id append(T value) {
        const Id id = next_id();
        if (id.valid()) {
            values_.push_back(std::move(value));
        }
        return id;
    }

    /// 按编号取元素；无效或越界编号返回 nullptr。返回指针在 append 后可能失效。
    [[nodiscard]] T* get(Id id) noexcept {
        return id.index < size() ? values_.data() + id.index : nullptr;
    }

    [[nodiscard]] const T* get(Id id) const noexcept {
        return id.index < size() ? values_.data() + id.index : nullptr;
    }

    /// 调用方已确认 id 属于本表时直接访问；越界仅由 assert 检查。
    [[nodiscard]] T& operator[](Id id) noexcept {
        assert(id.index < size());
        return values_[id.index];
    }

    [[nodiscard]] const T& operator[](Id id) const noexcept {
        assert(id.index < size());
        return values_[id.index];
    }

    /// 返回整个表的只读视图；该 span 在下一次 append 后可能失效。
    [[nodiscard]] std::span<const T> values() const noexcept { return values_; }
    [[nodiscard]] std::size_t size() const noexcept { return values_.size(); }

private:
    std::pmr::vector<T> values_;
};
