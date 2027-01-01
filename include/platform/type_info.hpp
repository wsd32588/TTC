/**
 * @file type_info.hpp
 * @brief 内置类型的目标布局表，以及基于目标位宽的十进制整数字面量选型规则。
 *
 * kTypeInfo 由 platform/target_layout.def 展开：生成器为 ast/builtin_type.def
 * 中的每个内置类型测量 sizeof 和 _Alignof（void 特殊处理为 0/0/None），并按
 * 同一顺序写出，因此数组下标就是 TypeId 的 index。布局与目标字节宽度来自目标
 * C 编译器探测（见 target.hpp），不是宿主 C++ 编译器的 sizeof。
 *
 * @par 数据所有权
 * kTypeInfo 是 inline constexpr 静态数组；type_info() 返回指向其中元素的指针，
 * 不转移所有权，指针在程序整个生命周期内有效。没有运行时分配。
 *
 * @par 与其他模块的关系
 * - target.hpp：提供 platform::bits_per_byte 等目标特性。
 * - ast/builtin_type.def 与 ast/id.hpp：决定 TypeId 编号和内置类型范围；语言层的
 *   整数转换等级（builtin_type.def 第四列，由 sema/type_view.hpp 的
 *   builtin_type_rank 读取）与这里的对象布局是两套数据。
 * - Parser：调用 decimal_literal_type() 决定十进制字面量的类型。
 * - sema/type_view.hpp 与 sema/integer.hpp：用 type_info() 读取大小、对齐和符号性；
 *   eval 与 IR 下层通过 TypeView 和 platform::bits_per_byte 计算整数位宽。
 *
 * @par 设计约束
 * - 只覆盖内置类型。TypeTable 中的指针、数组、函数、结构体、枚举没有 TypeInfo；
 *   type_info() 对无效 TypeId 和所有不小于内置类型数量的编号返回 nullptr。
 * - 生成表中 Void 的 size/alignment 为 0、signedness 为 None；浮点类型的
 *   signedness 也是 None，因此 None 只表示“不适用整数符号性”，不能与 Unsigned 混用。
 * - kTypeInfo 的顺序和长度必须与 ast/builtin_type.def 一一对应；生成器和
 *   test/builtin_type.cpp 都从同一份清单核对。
 */
#pragma once
#include "ast/id.hpp"
#include "platform/target.hpp"
#include "lib/ascii.hpp"
#include <bit>
#include <cstddef>
#include <iterator>
#include <cstddef>
#include <type_traits>

/// 内置类型是否具有整数符号性；None 表示该类型不按整数比较（void、float、double）。
enum class Signedness : std::uint8_t {
    None, ///< 不适用整数符号性。
    Signed, ///< 有符号整数类型。
    Unsigned, ///< 无符号整数类型。
};

/// 单个内置类型在目标上的对象布局；size 和 alignment 以目标字节为单位。
struct TypeInfo {
    std::size_t size; ///< sizeof(T)；Void 为 0。
    std::size_t alignment; ///< _Alignof(T)；Void 为 0。
    Signedness signedness; ///< 整数符号性；非整数为 None。
};

/// 按 TypeId.index 索引的内置类型布局表；行序由 target_layout.def 决定。
/// 首行是目标级字节数和指针特性（同样的值已由 target.hpp 的 target_features.def
/// 提供），这里让 TTC_TARGET_LAYOUT 展开为空；其余每行生成一个 TypeInfo。
inline constexpr TypeInfo kTypeInfo[] = {
#define TTC_TARGET_LAYOUT(bits, ptr_size, ptr_align)
#define TTC_TYPE_LAYOUT(Name, Size, Align, Sign) \
    TypeInfo{Size, Align, Signedness::Sign},
#include "platform/target_layout.def"
#undef TTC_TYPE_LAYOUT
#undef TTC_TARGET_LAYOUT
};

/**
 * @brief 查询内置类型的对象布局。
 * @param id 类型编号；可以无效，也可以是 TypeTable 中的复合类型。
 * @return id 为内置类型时返回指向 kTypeInfo 对应项的指针；否则返回 nullptr。
 * @pre 无；不要求 id.valid()。
 * @post 返回的指针指向静态存储期数组，始终有效；不修改表。
 * @note 内置类型范围与 kTypeInfo 的长度一致；复合类型没有 TypeInfo，需要由
 *       TypeTable 和后续布局逻辑处理，本函数不做解引用。
 */
constexpr const TypeInfo* type_info(TypeId id) noexcept {
    if (id.index >= std::size(kTypeInfo)) {
        return nullptr;
    }

    return &kTypeInfo[id.index];
}

/**
 * @brief 计算有符号整数在补码中除符号位外所需的位数。
 *
 * 对非负值返回 bit_width(value)；对负值返回 bit_width(~static_cast<U>(value))，
 * 也就是 |value|-1 的位宽。再加 1 个符号位即可判断它能否放入 N 位有符号类型：
 * signed_magnitude_bits(value) + 1 <= N。0 和 -1 返回 0，T 的最小值返回 T 的
 * 位宽减 1（例如 INT64_MIN 返回 63）。
 *
 * @param value 任意有符号整数值。
 * @return 0 到 T 位宽减 1 之间的位数，类型为 std::size_t。
 * @pre T 满足 std::signed_integral。
 * @post 无副作用；结果只取决于 value 的位模式和类型宽度。
 * @par Complexity 常数时间。
 * @see first_fitting_integer
 */
template <std::signed_integral T>
constexpr std::size_t signed_magnitude_bits(T value) noexcept {
    using U = std::make_unsigned_t<T>;
    U u = static_cast<U>(value);
    if (value < 0) {
        u = ~u;
    }
    return static_cast<std::size_t>(std::bit_width(u));
}

/**
 * @brief 按候选顺序选出第一个能容纳无符号数值的整数类型。
 *
 * 对每个候选，带符号类型额外保留 1 位符号位：
 * bits + sign <= size * platform::bits_per_byte，第一个满足的候选被返回。
 * 候选 Ids... 通常按 C 标准为某类字面量规定的顺序（由小到大）列出。
 *
 * @param value 待表示的数值，按无符号 64 位传入。
 * @return 第一个能容纳 value 的候选类型；所有候选都放不下时返回无效 TypeId{}。
 * @pre 每个候选都必须是有效的内置整数类型（signedness 不为 None，type_info(Ids)
 *      非空）；当前实现用 static_assert 解引用 type_info(Ids) 检查符号性，没有
 *      额外的空指针防护。
 * @post 不修改状态；结果只取决于 value 和 kTypeInfo。
 * @par Algorithm
 * 计算 bit_width(value)，顺序扫描候选并比较装载位数；无符号候选不需要额外位，
 * 有符号候选需要 1 位符号位。
 * @par Complexity O(sizeof...(Ids))。
 * @note 负值应使用 int64_t 重载；这里按无符号位模式处理。
 * @see decimal_literal_type, signed_magnitude_bits
 */
template<TypeId... Ids>
constexpr TypeId first_fitting_integer(
    std::uint64_t value
) noexcept {
    static_assert(
        ((type_info(Ids)->signedness != Signedness::None) && ...)
    );

    constexpr TypeId candidates[]{Ids...};
    const auto bits = static_cast<std::size_t>(
        std::bit_width(value)
    );

    for (TypeId id : candidates) {
        const auto& info = *type_info(id);
        const auto sign = info.signedness == Signedness::Signed ? 1u : 0u;

        if (bits + sign <= info.size * platform::bits_per_byte)
            return id;
    }

    return {};
}

/**
 * @brief 按候选顺序选出第一个能容纳有符号数值的整数类型。
 *
 * 与无符号重载使用相同的判定，但位宽取自 signed_magnitude_bits(value)。负值
 * 按补码数值位宽计算，候选本身是否有符号仍决定是否额外保留 1 位；因此负值与
 * 无符号候选组合时也可能被判定为可容纳，调用方需自行保证候选语义符合用途。
 * 当前仓库内 decimal_literal_type() 只调用无符号重载（Parser 保存的是 uint64_t
 * 位模式），该重载供持有 int64_t 的调用方使用。
 *
 * @param value 待表示的有符号数值。
 * @return 第一个满足 bits + sign <= size * platform::bits_per_byte 的候选类型；
 *         没有候选满足时返回无效 TypeId{}。
 * @pre 每个候选都必须是有效的内置整数类型；type_info(Ids) 非空。
 * @post 不修改状态；结果只取决于 value 和 kTypeInfo。
 * @par Algorithm
 * 用 signed_magnitude_bits(value) 求数值位宽，再顺序扫描候选。
 * @par Complexity O(sizeof...(Ids))。
 * @see signed_magnitude_bits, first_fitting_integer
 */
template<TypeId... Ids>
constexpr TypeId first_fitting_integer(
    std::int64_t value
) noexcept {
    static_assert(
        ((type_info(Ids)->signedness != Signedness::None) && ...)
    );

    constexpr TypeId candidates[]{Ids...};
    const auto bits = static_cast<std::size_t>(
        signed_magnitude_bits(value)
    );

    for (TypeId id : candidates) {
        const auto& info = *type_info(id);
        const auto sign = info.signedness == Signedness::Signed ? 1u : 0u;

        if (bits + sign <= info.size * platform::bits_per_byte)
            return id;
    }

    return {};
}

/**
 * @brief 按 C 十进制整数常量的类型规则，结合目标布局选择字面量类型。
 *
 * 无后缀时依次尝试 int、long、long long；后缀 u 尝试 unsigned int、unsigned long、
 * unsigned long long；l 尝试 long、long long；ul/lu 尝试 unsigned long、
 * unsigned long long；ll 只尝试 long long；ull/llu 只尝试 unsigned long long。
 * 后缀比较大小写不敏感，但混合大小写的 lL/Ll 会被拒绝（C 不允许该写法）。
 *
 * @param value 已解析的十进制数值，按整数位模式传入（Parser 使用 uint64_t）。
 * @param suffix 数字后面的后缀字符；空串表示无后缀。
 * @return 第一个能容纳 value 的内置类型；后缀不匹配、混合大小写或数值超出所有
 *         候选时返回无效 TypeId{}。
 * @pre value 来自数字串，suffix 只包含字母后缀；本函数不检查十进制数字本身。
 * @post 无副作用；Parser 收到无效 TypeId 后统一报 ExpectedExpression。
 * @par Algorithm
 * 先按后缀确定候选类型列表，再调用 first_fitting_integer。
 * @par Complexity O(候选数量)，为常数。
 * @note 当前只支持十进制字面量以及 u/l/ll 的大小写组合；不支持十六进制、八进制、
 *       二进制、字符/字符串、C23 新增后缀或厂商扩展后缀。
 * @warning 目标布局决定 long 的宽度；同一数值在不同 TTC_LAYOUT_FLAGS 下可能得到
 *          不同类型（例如 int 为 32 位时 2147483648 选择 long 或 long long）。
 * @see first_fitting_integer
 */
constexpr TypeId decimal_literal_type(
    std::uint64_t value,
    std::string_view suffix = {}
) noexcept {
    if (suffix.find("lL") != std::string_view::npos ||
        suffix.find("Ll") != std::string_view::npos) {
        return {};
    }
    if (suffix.empty()) {
        return first_fitting_integer<
            ast::int_type,
            ast::long_type,
            ast::long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "u")){
        return first_fitting_integer<
            ast::unsigned_int_type,
            ast::unsigned_long_type,
            ast::unsigned_long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "l")){
        return first_fitting_integer<
            ast::long_type,
            ast::long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "ul") ||
        ascii::iequals(suffix, "lu")){
        return first_fitting_integer<
            ast::unsigned_long_type,
            ast::unsigned_long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "ll")){
        return first_fitting_integer<
            ast::long_long_type
        >(value);
    }
    if (ascii::iequals(suffix, "ull") ||
        ascii::iequals(suffix, "llu")) {
        return first_fitting_integer<
            ast::unsigned_long_long_type
        >(value);
    }

    return {};
}