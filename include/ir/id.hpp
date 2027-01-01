/**
 * @file id.hpp
 * @brief IR 内的强类型编号：指令、栈槽、标签和常量池下标。
 *
 * @par 数据所有权
 * 这些别名只包装一个 32 位下标，不拥有任何表或元素。编号的含义由所属
 * IRFunction 的表决定：InstId 指向指令表，SlotId 指向槽类型表，ConstId
 * 指向常量池，LabelId 由标签计数器分配。Id::invalid（UINT32_MAX）表示无效。
 *
 * @par 与其他模块的关系
 * 底层模板为 ast::Id。IRFunction 的 append/add_local/new_label/add_constant
 * 负责分配编号；IRInst、Operand/PackedData、verify 和 dump 使用这些编号。
 * 每个 IRFunction 各自从 0 开始编号，相同下标在两个函数中互不相关。
 *
 * @par 设计约束
 * - 编号不编码所属表或函数身份；不同 Tag 的类型不能互换，但同一个编号
 *   跨函数比较没有意义。跨函数引用需要额外的函数/符号身份。
 * - 成功的分配只追加、不复用编号；分配失败返回 invalid，且不推进计数。
 *   append 失败时只回滚该次调用内部临时加入的常量池条目，已经交给调用方的
 *   编号不会失效；被回滚的下标之后可以重新使用。
 * - InstId 等于指令在 instructions() 中的位置，SlotId 等于槽在槽表中的
 *   位置；这些是所属 IRFunction 内部的下标，不是源码对象编号。
 */
#pragma once

#include "ast/id.hpp"

struct InstTag;
struct SlotTag;
struct LabelTag;
struct ConstTag;
struct CallSiteTag;

/// 指令在所属 IRFunction 指令表中的下标；用于引用指令结果。
using InstId = ast::Id<InstTag>;
/// 栈槽在所属 IRFunction 槽类型表中的下标；形参槽在前，局部变量槽在后。
using SlotId = ast::Id<SlotTag>;
/// 控制流标签编号；由 IRFunction::new_label 分配，需由 Label 指令定义。
using LabelId = ast::Id<LabelTag>;
/// 大整数常量在所属 IRFunction 常量池中的下标。
using ConstId = ast::Id<ConstTag>;

using CallSiteId = ast::Id<CallSiteTag>;
