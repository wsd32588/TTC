/**
 * @file dump.hpp
 * @brief 把 IRFunction/IRModule 打印为文本 IR 的接口。
 *
 * @par 数据所有权
 * 本接口不拥有函数、模块或输出流。它只读 const IRFunction/IRModule 并把文本
 * 写入调用方提供的 std::ostream，不保存流或对象指针，也不关闭/刷新流。
 *
 * @par 与其他模块的关系
 * dump 使用 IRFunction 的 instructions()/unpack_operand()、IROpcodeInfo 的
 * spelling/operand_count/has_result 以及 ast::type_spelling 打印类型。CLI 的
 * --dump-ir 使用本接口，test/ir_dump.cpp、test/ir_module.cpp 等测试逐字比较
 * 输出，因此文本格式是加载在测试上的契约。verify 不修改 IR，也不被 dump
 * 自动调用。
 *
 * @par 设计约束
 * - 输出只描述 IRFunction 中保存的数据：不补函数名（单函数重载）、不解析
 *   类型别名、不打印源码位置或链接属性。
 * - 操作数按顺序打印为：立即数（有符号十进制）、L<标签>、&<槽>、%<结果>；
 *   立即数的符号性不受 IRIntType 影响。
 * - 单函数重载每条指令一行；模块重载在函数之间插入一个空行，不输出尾随空行。
 * - dump 不验证 IR；遇到畸形操作数时依赖 unpack_operand 的断言/回退行为。
 */
#pragma once

#include <iosfwd>

class IRFunction;
class IRModule;

/**
 * @brief 逐条打印一个函数的指令流，不打印函数头或名字。
 * @param fn 要打印的函数；其指令表按存储顺序输出。
 * @param out 接收文本的流。
 * @post 每条指令以换行结束；空函数不产生输出。
 * @warning 无效操作码在 Debug 下断言，关闭断言时打印 "<invalid>"；无效或
 *          越界的压缩操作数可能被省略或触发 unpack_operand 的断言。
 * @par Complexity
 * 与指令条数及输出的操作数数量成线性关系。
 * @see dump_ir(const IRModule&, std::ostream&), verify
 */
void dump_ir(const IRFunction& fn, std::ostream& out);

/**
 * @brief 打印整个模块：按顺序输出函数头、函数体，函数之间空一行。
 * @param module 要打印的模块；函数按 functions() 顺序输出。
 * @param out 接收文本的流。
 * @post 空模块不产生输出；非空模块最后一行是最后一个函数的 "}"，其后没有
 *       额外的空行。
 * @warning 函数签名使用 ast::type_spelling；TypeId 无效时打印
 *          "<invalid-type>"。形参表为空时统一打印 "(void)"，不保留源码中
 *          "()" 与 "(void)" 的差别。
 * @par Complexity
 * O(函数个数 + 总指令数)。
 * @see dump_ir(const IRFunction&, std::ostream&)
 */
void dump_ir(const IRModule& module, std::ostream& out);
