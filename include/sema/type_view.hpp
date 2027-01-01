/**
 * @file type_view.hpp
 * @brief 内置类型的整数等级、目标布局与无符号对应类型的轻量视图。
 *
 * TypeView 只包装一个 TypeId，通过 ast/builtin_type.def 的整数等级和
 * platform/type_info.hpp 的目标布局提供 rank/size/alignment/signedness/
 * unsigned_type 查询。它不持有类型表，也不判断 TypeId 是否属于当前
 * 翻译单元的 TypeTable；只有内置类型（id.index < builtin_type_count）
 * 才被视为有效。void/float/double 是有效内置类型，但不是整数。
 *
 * @par 数据所有权
 * TypeView 仅保存一个 TypeId，与 TypeId 等宽（test/type_view.cpp 有
 * static_assert）。类型名、等级、大小、对齐和符号性都来自编译期常量表
 * （ast::kBuiltinTypeNames、ast::builtin_type.def、platform::kTypeInfo）；
 * 没有堆分配，不借用调用方的 TypeTable。kUnsignedTypes 和 unsigned_id<T>()
 * 在编译期生成。
 *
 * @par 与其他模块的关系
 * - ast/builtin_type.def：内置类型的唯一清单，枚举编号、整数等级和 C
 *   拼写由同一份定义展开。
 * - platform/type_info.hpp：提供目标相关的大小、对齐和符号性；char 是否
 *   有符号由目标布局决定（本机 x86-64 配置为 Signed）。
 * - sema/integer.hpp：整数提升和通常算术转换通过 builtin_type_rank() 与
 *   types::reflect() 使用本文件。
 * - eval/evaluator.cpp：按 size()/is_signed() 分派到具体的 32/64 位整数
 *   运算模板。
 *
 * @par 设计约束
 * - 内置类型编号必须从 0 开始并与 builtin_type.def 的行顺序一致；新增
 *   类型放在末尾，以保持已有 TypeId 不变。
 * - builtin_type_rank() 对无效、非内置、void、float、double 返回 0；
 *   rank==0 表示“不是整数”，不同于 C 整数等级从 1 开始的编号。
 * - TypeView::valid() 只表示“是内置类型”；size()/alignment() 对无效编号
 *   返回 0。void 的有效大小为 0。
 * - 这些查询都是 constexpr/noexcept，不修改任何状态，也不做运行时诊断。
 */
#pragma once
#include "ast/id.hpp"
#include "ast/builtin_type.hpp"
#include "platform/type_info.hpp"

#include <string_view>

/// 返回内置类型的 C 整数转换等级；无效、非内置、void、float、double 返回 0。
///
/// 等级来自 ast/builtin_type.def：char/signed char/unsigned char=1，
/// short/unsigned short=2，int/unsigned int=3，long/unsigned long=4，
/// long long/unsigned long long=5；同宽的有符号/无符号类型共享等级。
/// 函数只按 TypeId 编号查表，不读取目标布局。
///
/// @param type 内置类型编号；任意 TypeId 都安全。
/// @return 整数等级；rank==0 表示不是整数类型。
/// @see types::TypeView::rank
constexpr unsigned builtin_type_rank(TypeId type) noexcept {
    // 用 ast/builtin_type.def 的每一行生成 case：TypeId 编号 -> 整数等级。
    // 宏只在下面 include 期间有效，随后立即 #undef，避免污染包含者。
    switch (type.index) {
#define BUILTIN_TYPE(Name, id, spelling, rank) \
        case ast::id.index: return rank;
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
        default:
            return 0;
    }
}

namespace types {

/// C++ 类型 T 到内置 TypeId 的编译期映射；只有 ast/builtin_type.def 中
/// 登记的 T 有特化，未登记类型实例化 TypeOf<T> 会得到不完整类型。
template<typename T>
struct TypeOf;

/// 用 ast/builtin_type.def 的每一行为 T 生成 TypeOf 特化。
/// 宏在 include 后立即 #undef；不引入新的 C++ 类型，只绑定已有内置类型。
#define BUILTIN_TYPE(Name, id, T, rank)              \
    template<> struct TypeOf<T> {                    \
        static constexpr TypeId value = ast::id;     \
    };
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE

/// 取 C++ 类型 T 对应的内置 TypeId；T 必须在内置类型清单中。
/// @see TypeOf
template<typename T>
inline constexpr TypeId id_of = TypeOf<T>::value;

/// 返回 T 对应的无符号内置类型编号。
/// 对无符号 T 返回自身，对有符号 T 返回同宽无符号类型；bool、非整数
/// 类型和清单外类型返回无效 TypeId。映射通过 std::make_unsigned_t<T>
/// 完成，不创建 TypeTable 条目。
template<typename T>
constexpr TypeId unsigned_id() noexcept {
    // bool 不能作为 make_unsigned 的输入，也不参与本项目的整数提升。
    if constexpr (std::is_integral_v<T> &&
                  !std::is_same_v<T, bool>) {
        return id_of<std::make_unsigned_t<T>>;
    }
    return {};
}

/// 以 BuiltinType 编号为下标的“对应无符号类型”表；非整数或 void 位置
/// 为无效 TypeId。由 ast/builtin_type.def 的每一行展开，下标必须与
/// BuiltinType 枚举保持一致；每一行为 T 生成一个 unsigned_id<T>() 表项。
/// @see TypeView::unsigned_type
inline constexpr TypeId kUnsignedTypes[] = {
#define BUILTIN_TYPE(Name, id, T, rank) unsigned_id<T>(),
#include "ast/builtin_type.def"
#undef BUILTIN_TYPE
};

/// 内置类型的轻量只读视图；保存一个 TypeId，所有查询 O(1)。
///
/// 不拥有类型数据、不检查 TypeId 是否属于某个 TypeTable；只有内置类型
/// 编号被视为有效。视图对象可随意复制/赋值，不延长任何外部数据的寿命。
///
/// @invariant id_ 原样保存构造时的 TypeId，不规范化、不验证；无效编号
///             通过 valid()/rank() 等查询获得安全默认值。
class TypeView {
public:
    /// 以 TypeId 构造视图；不检查编号有效性。
    constexpr explicit TypeView(TypeId id) noexcept
    : id_(id) {}

    /// 是否为内置类型（含 void/float/double）；非内置或无效编号为 false。
    constexpr bool valid() const noexcept {return ast::is_builtin_type(id_);}
    /// 返回构造时保存的 TypeId。
    constexpr TypeId id() const noexcept {return id_;}
    /// 返回 C 类型拼写；无效编号返回 "<invalid-type>"。
    /// @see ast::type_spelling
    constexpr std::string_view name() const noexcept {
        return ast::type_spelling(id_);
    }

    /// 返回整数等级；非整数或无效类型返回 0。
    /// @see builtin_type_rank
    constexpr unsigned rank() const noexcept {
        return builtin_type_rank(id_);
    }
    /// 以目标字节为单位的大小；无效编号返回 0（void 也是 0）。
    constexpr std::size_t size() const noexcept {
        return valid() ? type_info(id_)->size : 0;
    }

    /// 以目标字节为单位的对齐；无效编号返回 0。
    constexpr std::size_t alignment() const noexcept {
        return valid() ? type_info(id_)->alignment : 0;
    }

    /// 返回对应的无符号内置类型；无效编号以及 void/float/double 返回
    /// 无效 TypeId。无符号类型返回自身，有符号类型返回同等级无符号类型。
    constexpr TypeId unsigned_type() const noexcept {
       return valid() ? kUnsignedTypes[id_.index] : TypeId{};
    }

    /// rank!=0 即为整数；void/float/double 与无效编号为 false。
    constexpr bool is_integer() const noexcept {return rank() != 0;}
    /// 仅当类型有效且目标符号性为 Signed 时为 true；unsigned/None/无效为 false。
    constexpr bool is_signed() const noexcept {
        return valid() &&
            type_info(id_)->signedness == Signedness::Signed;
    }
private:
    TypeId id_; ///< 仅保存编号，不拥有类型表或名称内存。
};

/// 由 C++ 类型 T 取得 TypeView；T 必须在内置类型清单中。
template<typename T>
constexpr TypeView reflect() noexcept {
    return TypeView{id_of<T>};
}

/// 由 TypeId 取得 TypeView；不验证编号，也不访问 TypeTable。
constexpr TypeView reflect(TypeId id) noexcept {
    return TypeView{id};
}
}
