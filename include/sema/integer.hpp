/**
 * @file integer.hpp
 * @brief 整数提升与通常算术转换：只计算 C 整数类型规则，不求值、不改 AST。
 *
 * integer_promotion 对单个类型做整数提升；usual_arithmetic_conversion 先
 * 提升两个操作数再求公共运算类型。两者都只返回 TypeId，不转换数值、
 * 不插入转换节点。
 *
 * @par 数据所有权
 * 无状态、无堆分配；输入输出都是 TypeId 值。类型等级和布局来自
 * ast/builtin_type.def 与 platform::kTypeInfo，不借用调用方的 TypeTable。
 *
 * @par 与其他模块的关系
 * - sema/type_view.hpp：提供等级、大小、符号性和对应无符号类型。
 * - Parser：make_binary 用 usual_arithmetic_conversion 校验并保存二元结果
 *   类型（关系/相等/逻辑固定为 int）；unary 用 integer_promotion 保存
 *   除 `!` 外的结果类型（`!` 的结果类型是 int）。
 * - sema/operand_type.hpp：求值器和 IRBuilder 用它重新推导操作数/计算
 *   类型；这正是“表达式结果类型”和“操作数计算类型”可能不同的地方。
 * - 本文件不依赖 AST、求值器或 IR。
 *
 * @par 设计约束
 * - 只支持内置整数类型；非整数（void/float/double）、自定义/指针类型和
 *   无效 TypeId 返回无效 TypeId，由调用方转成语言错误。
 * - 规则中的宽度和符号性来自目标布局；当前 x86-64 目标 int=4 字节、
 *   long=8 字节、long long=8 字节。
 * - 函数为 constexpr noexcept，不缓存、不修改全局状态；结果只取决于输入
 *   类型和目标布局。
 */
#pragma once
#include "ast/id.hpp"
#include "platform/type_info.hpp"
#include "sema/type_view.hpp"

namespace sema {

/**
 * @brief 对单个整数类型执行 C 整数提升（integer promotion）。
 * @param type 待提升的类型编号；允许无效 TypeId。
 * @return 提升后的类型；非整数或无效输入返回无效 TypeId。
 *
 * @pre 无。
 * @post 不修改任何状态；纯函数。
 *
 * @par Algorithm
 * 1. 取 builtin_type_rank(type)；rank==0（void/float/double、非内置类型、
 *    无效编号）直接返回无效 TypeId。
 * 2. rank >= rank(int) 时原样返回：int 及更宽类型（含无符号版本）不提升。
 * 3. 对 rank < rank(int) 的类型：若源类型有符号，或源大小小于 int，返回
 *    int；否则（无符号且大小不小于 int，但等级低于 int）返回 unsigned int。
 *
 * 当前目标上 char/signed char/unsigned char 为 1 字节、short 族为 2 字节，
 * 都小于 4 字节的 int，因此窄整数全部提升为 int；char 是否有符号由目标
 * 布局决定，但当前两种情况下都提升为 int。无符号分支保留给“与 int 等宽
 * 但等级更低”的窄类型。
 *
 * @note 提升结果是表达式/操作数的计算类型，不是数值转换；数值截断/扩展
 *       由求值器或 IR 降级按目标类型宽度和符号性处理。
 * @warning unsigned int 及更宽类型不会被提升为 int。
 * @see usual_arithmetic_conversion, types::TypeView
 */
constexpr TypeId integer_promotion(TypeId type) noexcept {
    const unsigned rank = builtin_type_rank(type);

    if (rank == 0) return {};

    if (rank >= builtin_type_rank(ast::int_type))
        return type;

    const auto& src = *type_info(type);
    const auto& dst = *type_info(ast::int_type);

    if (src.signedness == Signedness::Signed ||
        src.size < dst.size) {
        return ast::int_type;
    }

    return ast::unsigned_int_type;
}

/**
 * @brief 对两个整数类型执行 C 通常算术转换（usual arithmetic conversions）。
 * @param lhs 左操作数类型编号；允许无效 TypeId。
 * @param rhs 右操作数类型编号；允许无效 TypeId。
 * @return 两个操作数共同的运算类型；提升后任一不是整数时返回无效 TypeId。
 *
 * @pre 无。
 * @post 不修改任何状态；纯函数。
 *
 * @par Algorithm
 * 1. 分别调用 integer_promotion(lhs/rhs)；任一结果不是整数则返回无效 TypeId。
 * 2. 两者相同则返回该类型。
 * 3. 符号性相同且等级不同：返回等级较高者；提升后同符号性、同等级的
 *    不同类型不会出现（同类型已在第 2 步返回）。
 * 4. 符号性不同：令 s 为有符号类型、u 为无符号类型。
 *    - u.rank() >= s.rank()：返回 u。
 *    - 否则若 s.size() > u.size()：返回 s。
 *    - 否则返回 s.unsigned_type()（有符号类型对应的无符号版本）。
 *
 * 第 4 步用字节大小代替“s 能否表示 u 的全部值”的完整值域判断；在当前
 * 目标（int=4、long=8、long long=8 字节）上两者等价。若出现不满足该
 * 假设的宽度布局，需要重新核对。
 *
 * @note 返回的是操作数/计算类型，不是表达式的结果类型。比较、相等和逻辑
 *       运算的结果类型在 Parser 中固定为 int；本函数只回答“按什么共同
 *       类型计算”，不负责把结果缩窄或写入 AST。
 * @warning 仅支持整数；指针算术、浮点、用户定义类型等返回无效 TypeId。
 * @see integer_promotion, sema/operand_type.hpp
 */
constexpr TypeId usual_arithmetic_conversion(
    TypeId lhs,
    TypeId rhs
) noexcept {
    const auto left = types::reflect(integer_promotion(lhs));
    const auto right = types::reflect(integer_promotion(rhs));

    if (!left.is_integer() ||
        !right.is_integer()){
        return {};
    }

    if (left.id() == right.id()) {
        return left.id();
    }

    bool equal_rank = left.rank() == right.rank();
    if (!equal_rank) {
        if (left.is_signed() == right.is_signed()) {
            return left.rank() > right.rank()
                ? left.id() : right.id();
        }
    }

    const auto s = left.is_signed() ? left : right;
    const auto u = left.is_signed() ? right : left;

    if (u.rank() >= s.rank()) return u.id();
    if (s.size() > u.size()) return s.id();

    return s.unsigned_type();
}
}
