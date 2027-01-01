/**
 * @file verify.hpp
 * @brief IRFunction/IRModule 的结构合法性检查接口。
 *
 * @par 数据所有权
 * verify 不拥有也不修改被检查的 IR；它只读函数/模块，不保存指针。错误通过
 * CodeResult<void> 按值返回；实现中的临时状态（标签定义/引用表）在调用结束
 * 时销毁，不写回 IR。
 *
 * @par 与其他模块的关系
 * verify 依赖 IRFunction 的压缩指令、常量池大小、槽类型和标签计数，以及
 * IROpcodeInfo 与 lower_integer_type。它通常检查 IRBuilder 的产物或测试
 * 手工构造的 IR；dump 和 x86_64 后端不会自动调用它，调用方需要显式检查。
 *
 * @par 设计约束
 * - 检查的是结构与引用范围，不是完整 C 语义：不验证结果的使用支配关系、
 *   可达性、SSA 性质、函数返回类型与 Ret 的匹配，也不验证运算类型宽度。
 * - 错误类别：invalid_argument 表示结构/形状/终结/标签定义错误；
 *   result_out_of_range 表示 Result/Constant/Label/Slot 下标越界；
 *   operation_not_supported 表示在需要值的位置使用了 Label/Slot（当前 IR
 *   只允许它们出现在专门的操作数位置）；槽类型无法映射为整数时传播
 *   lower_integer_type 的错误。
 * - verify 不保证 IR 可被后端执行；只保证通过当前实现列出的结构不变量。
 */
#pragma once
#include "lib/result.hpp"

class IRFunction;
class IRModule;

/**
 * @brief 检查单个函数的结构不变量。
 * @param fn 要检查的函数。
 * @return 通过时 Ok；失败时返回第一个发现的错误。
 * @pre fn 的指令、常量池、槽表和标签计数来自 IRFunction 的公开构造路径，
 *      或测试以同样方式构造；检查器不依赖源码或类型表内容。
 * @post 不修改 fn；空函数被视为无效。
 * @warning 只检查线性指令顺序中的引用，不检查跨分支的支配关系；当前允许
 *          标签之后的不可达指令，只要终结规则成立。
 * @par Complexity
 * O(指令数 + label_count()) 时间，O(label_count()) 额外空间。
 * @see verify(const IRModule&), dump_ir
 */
CodeResult<void> verify(const IRFunction& fn);

/**
 * @brief 按顺序检查模块中的每个函数。
 * @param module 要检查的模块；空模块视为通过。
 * @return 全部通过时 Ok；否则返回第一个失败函数的错误。
 * @post 不修改模块；某个函数失败后不再检查后续函数，也不汇总多个错误。
 * @warning 不检查函数之间的重名、调用或签名一致性；函数编号只是模块内下标。
 * @par Complexity
 * O(总指令数 + 各函数标签数)。
 * @see verify(const IRFunction&)
 */
CodeResult<void> verify(const IRModule& module);
