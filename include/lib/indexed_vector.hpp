#pragma once

#include <cassert>
#include <cstddef>
#include <memory_resource>
#include <span>
#include <utility>
#include <vector>

// 只追加，编号在同一张表内不复用。扩容后 ID 仍有效，指针、引用和 span 要重新取。
template<class T, class Id>
class IndexedVector {
public:
    explicit IndexedVector(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) : values_(mr) {}

    [[nodiscard]] Id next_id() const noexcept {
        // 留出无效编号，先检查再缩窄。
        if (size() >= Id::invalid) {
            return {};
        }
        return Id{static_cast<decltype(Id::index)>(size())};
    }

    [[nodiscard]] Id append(T value) {
        const Id id = next_id();
        if (id.valid()) {
            values_.push_back(std::move(value));
        }
        return id;
    }

    [[nodiscard]] T* get(Id id) noexcept {
        return id.index < size() ? values_.data() + id.index : nullptr;
    }

    [[nodiscard]] const T* get(Id id) const noexcept {
        return id.index < size() ? values_.data() + id.index : nullptr;
    }

    // 调用方已确认 id 属于本表时才用下标。
    [[nodiscard]] T& operator[](Id id) noexcept {
        assert(id.index < size());
        return values_[id.index];
    }

    [[nodiscard]] const T& operator[](Id id) const noexcept {
        assert(id.index < size());
        return values_[id.index];
    }

    [[nodiscard]] std::span<const T> values() const noexcept { return values_; }
    [[nodiscard]] std::size_t size() const noexcept { return values_.size(); }

private:
    std::pmr::vector<T> values_;
};
