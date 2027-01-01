/**
 * @file lower_integer_type.hpp
 * @brief 把 C 的整数 TypeId 映射为 IR 的 IRIntType（宽度与符号性）。
 *
 * @par 数据所有权
 * 本文件不拥有数据；只通过 types::reflect 读取内置类型的编译期描述，返回
 * 按值的 IRIntType。输入 TypeId 不属于本函数，调用方保证其来源有效。
 *
 * @par 与其他模块的关系
 * 内部头文件，供 ir_builder.cpp 为算术/槽指令选择 int_type、供 verify.cpp
 * 验证 LoadSlot/StoreSlot 与槽类型一致；类型信息来自 sema/type_view.hpp 和
 * platform/type_info.hpp 的目标布局，错误使用 eval/eval_error.hpp 的类别。
 *
 * @par 设计约束
 * - 只接受内置的 32 位或 64 位整数类型；无效/非内置、void、浮点、char、
 *   short 等其他宽度都返回错误。调用方应在需要整数 IR 类型之前完成整数提升。
 * - 宽度按目标字节大小乘 platform::bits_per_byte 计算，不假设宿主 C++ 的
 *   int/long 宽度；符号性来自目标布局的 signedness。
 * - 非整数或其他宽度统一返回 EvalError::InvalidExpression；不发出诊断位置，
 *   也不检查 TypeId 是否属于某个 TypeTable。
 */
#pragma once

#include "ast/id.hpp"
#include "eval/eval_error.hpp"
#include "ir/type.hpp"
#include "platform/target.hpp"
#include "lib/result.hpp"
#include "sema/type_view.hpp"

/**
 * @brief 把整数 TypeId 映射为 IR 的宽度/符号性分类。
 * @param id C 类型的 TypeId；通常来自表达式类型、槽类型或提升后的类型。
 * @return 32/64 位且带符号性时返回对应的 IRIntType；无效、非整数、
 *         非内置或其他宽度返回 EvalError::InvalidExpression。
 * @pre 调用方按 C 语义选定要表示的整数类型（表达式结果类型或槽类型）；
 *      本函数不会替调用方做整数提升或通常算术转换。
 * @post 不修改任何状态；结果只取决于平台的类型布局，不依赖宿主 C++ 类型。
 * @par Algorithm
 * 用 types::reflect(id) 取得 TypeView，先拒绝非整数，再按目标字节大小乘
 * bits_per_byte 分派到 32/64 位，最后按目标布局的 is_signed() 选择
 * I32/U32 或 I64/U64。
 * @par Complexity
 * O(1)，无分配。
 * @warning 该函数只识别内置类型；用户自定义 TypeId 不会被当作整数类型。
 * @see IRIntType, types::reflect
 */
inline CodeResult<IRIntType> lower_integer_type(TypeId id) {
    const auto type = types::reflect(id);
    if (!type.is_integer()) return make_error_code(EvalError::InvalidExpression);
    switch (type.size() * platform::bits_per_byte) {
    case 32:
        return CodeResult<IRIntType>::Ok(type.is_signed() ? IRIntType::I32 : IRIntType::U32);
    case 64:
        return CodeResult<IRIntType>::Ok(type.is_signed() ? IRIntType::I64 : IRIntType::U64);
    default:
        return make_error_code(EvalError::InvalidExpression);
    }
}
