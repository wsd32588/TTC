#include "ast/var.hpp"
#include "lib/indexed_vector.hpp"

#include <concepts>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory_resource>
#include <span>

template<class Id>
concept CanIndexDecl = requires(const IndexedVector<VarDecl, VarDeclId>& table, Id id) {
    table.get(id);
    table[id];
};
static_assert(CanIndexDecl<VarDeclId> && !CanIndexDecl<ExprId>);

// 用 8 位编号跑到耗尽，覆盖保留值和缩窄边界。
struct SmallId {
    static constexpr auto invalid = std::numeric_limits<std::uint8_t>::max();
    std::uint8_t index = invalid;
    bool valid() const noexcept { return index != invalid; }
};

bool check_storage() {
    std::pmr::monotonic_buffer_resource memory;
    IndexedVector<int, SmallId> table(&memory);
    if (table.get({}) || table.get({0}) || !table.values().empty()) {
        return false;
    }
    for (int i = 0; i < SmallId::invalid; ++i) {
        const SmallId id = table.append(i);
        if (id.index != i || table.get(id) != &table[id] || table[id] != i) {
            return false;
        }
    }
    if (table.next_id().valid() || table.append(999).valid() ||
        table.size() != SmallId::invalid || table.get({})) {
        return false;
    }

    table[SmallId{0}] = -1;
    const auto& view = table;
    static_assert(std::same_as<decltype(table.values()), std::span<const int>>);
    return view.values().size() == SmallId::invalid &&
           view.get({0}) == view.values().data() && view[{0}] == -1 &&
           view[{254}] == 254 && !view.get({});
}

bool check_declarations() {
    VarDeclTable table;
    if (table.add("", ast::int_type, VarKind::Local).valid() ||
        table.add("x", {}, VarKind::Local).valid()) {
        return false;
    }
    const VarDeclId outer = table.add("x", ast::int_type, VarKind::Parameter);
    const VarDeclId inner = table.add("x", ast::char_type, VarKind::Local);
    const auto* param = table.get(outer);
    const auto* local = table.get(inner);
    return outer.index == 0 && inner.index == 1 && table.size() == 2 &&
           param && param->name == "x" && param->type == ast::int_type &&
           param->kind == VarKind::Parameter &&
           local && local->name == "x" && local->type == ast::char_type &&
           local->kind == VarKind::Local && !table.get({}) && !table.get({2});
}

int main() {
    if (!check_storage()) {
        std::fputs("IndexedVector lookup or ID exhaustion failed\n", stderr);
        return 1;
    }
    if (!check_declarations()) {
        std::fputs("VarDeclTable rejected or confused declarations\n", stderr);
        return 1;
    }
    return 0;
}
