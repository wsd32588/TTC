/**
 * @file x86_64.hpp
 * @brief x86-64 后端接口：把 IRModule 降为 GNU as Intel 语法汇编。
 *
 * 目标约定是 x86-64 Linux System V ABI：整数参数依次使用 rdi、rsi、rdx、rcx、
 * r8、r9，返回值放 rax，rbp 为帧指针。调用者负责在 call 前把 rsp 对齐到 16
 * 字节，因此进入函数时 rsp % 16 == 8；本后端 push rbp 后保持 16 字节对齐。
 * 当前阶段只支持寄存器传参、RAX 返回和无调用的整数指令；第 7 个及以后的
 * 整数参数、栈上参数、调用以及多返回寄存器尚未实现。
 *
 * @par 数据所有权
 * x86_64 不拥有 IRModule、IRFunction 或名字：generate() 只读模块，并把汇编
 * 文本写入构造时借用的 std::ostream。current_function_ 借用 IRFunction::name()
 * 的 string_view，通常指向 FileTable 中的源码；调用方必须保证模块、函数名和
 * 输出流在整个 generate() 期间存活，且不要把该借用保存到下一轮。
 *
 * @par 与其他模块的关系
 * 上游是 IRBuilder 产出的 IRModule：IRInst 经 emit_inst 降低为 MInst。栈帧布局
 * 由 stack_frame.hpp 的 layout_frame/slot_offset/result_offset 决定；参数寄存器
 * 与栈对齐来自 platform/platform.hpp 的 kDefaultPlatform。下游是 x86_64.cpp 的
 * emit()/汇编文本，再由外部 GCC/as 汇编链接。本文件不进行常量折叠、优化或
 * 寄存器分配，也不调用 IR verifier；输入模块应满足 verifier 的指令、标签和
 * 槽位不变量，否则可能触发断言或产生非法汇编。
 *
 * @par 设计约束
 * - 每个 IR 值占一个 8 字节栈槽，运算时才按 IRIntType 选择 32/64 位子寄存器
 *   和有/无符号指令；没有活跃性分析和寄存器分配。
 * - 输出固定为 GNU as 的 `.intel_syntax noprefix`，并假设运行在 Linux x86-64
 *   System V 环境；Platform 目前只用于参数寄存器、栈对齐等常量。
 * - 错误通过 CodeResult<void> 返回，遇到第一个失败就停止后续函数发射；已经
 *   写入输出流的前缀文本不会回滚，调用方需像 CLI 一样先写临时流再提交。
 */

#pragma once

#include "codegen/x86_64_instruction.hpp"
#include "lib/result.hpp"
#include "ir/operand.hpp"
#include "stack_frame.hpp"
#include "ir/function.hpp"
#include "ir/ir_module.hpp"

#include <cstdint>
#include <iosfwd>

namespace codegen {

/**
 * @brief 有状态的 x86-64 汇编文本生成器，一次生成一个 IR 模块。
 *
 * 生成器只持有输出流和一个当前函数名借用；每个函数的发射都重新计算栈帧，
 * 不跨函数保留 MInst 或 IR 指针。generate() 是唯一的生成入口，在同一流上调用
 * 会在已有内容后继续追加（不重置流状态）。
 */
class x86_64 {
public:
    /// 绑定输出流；流必须比 x86_64 对象活得久，且 generate() 期间保持有效。
    x86_64(std::ostream& out) : out_(out) {}

    /**
     * @brief 依次发射模块中的所有函数。
     * @param module 待生成的 IR 模块；只读，不修改。
     * @return 成功返回 Ok()；任一函数布局失败或遇到未支持指令时返回首个错误。
     * @pre 模块满足 IR verifier 不变量（函数至少一条指令、最后一条为无结果的
     *      终结指令、InstId/SlotId/LabelId 在范围内），且函数名在模块内互异。
     * @post 成功时输出流包含文件头、所有函数定义和 GNU-stack 段；失败时输出流
     *       可能已有部分文本，调用方应丢弃。
     *
     * @par Algorithm
     * 先输出文件级指令，再按 module.functions() 的顺序逐函数调用 emit_function；
     * 每个函数独立完成布局、prologue、参数落栈和指令/标签发射。任意 TRY 传播
     * 的错误立即终止，后续函数不再生成。
     *
     * @par 错误传播
     * 错误码保留原始 std::error_code，不发诊断文本（由 CLI 打印）；Debug 构建
     * 的 Diagnostic 记录首次产生错误的位置。错误不会回滚已写入 out_ 的内容。
     */
    CodeResult<void> generate(const IRModule& module);

private:
    /**
     * @brief 为一个 IRFunction 计算帧并发射 prologue、参数和全部指令。
     * @param fn 已降低的函数；名字借用自 fn.name()，槽数与指令数决定帧大小。
     * @return 成功 Ok()；layout_frame 或任一指令发射失败时返回错误。
     * @pre fn.instructions() 非空，且最后一条指令是无结果的终结指令（Ret、
     *      RetNoValue 或 Jmp）；fn.param_types().size() 等于形参槽数，且这些槽
     *      位于 0..n-1。
     * @post 已向 out_ 写入 `.globl`、函数符号标签、prologue、参数存储和按指令
     *       顺序排列的函数体；current_function_ 仍指向 fn.name() 的借用。
     *
     * @par Algorithm
     * 以 slot_count() 和 instructions().size()-1 调用 layout_frame：结果槽数取
     * 指令数减一，因为最后一条终结指令不产生结果，而结果槽直接按 InstId 编号。
     * 然后输出函数符号、prologue、把前 n 个参数从参数寄存器搬进对应槽，最后
     * 按 InstId 顺序逐条调用 emit_inst；Label 和分支也在同一次线性扫描中发射。
     *
     * @warning 不调用 IR verifier，也不检查空指令表；不符合前置条件的模块可能
     *          触发断言或产生错误标签/偏移。当前所有函数都导出为 `.globl`，
     *          IRFunction 还没有 static/内部链接信息。
     */
    CodeResult<void> emit_function(const IRFunction& fn);

    /**
     * @brief 把一个 IR 操作数的值以 64 位形式装入指定寄存器。
     * @param operand 已完成 unpack 的操作数；kind 只能是 Immediate、Result 或 Slot。
     * @param dst 目标寄存器（调用点使用 Rax 或 Rcx）。
     * @param frame 当前函数栈帧，用于把 InstId/SlotId 换成 rbp 偏移。
     * @return 成功 Ok()；kind 为其他值（如 Label/Constant/Invalid）时返回
     *         std::errc::invalid_argument。
     * @pre operand 的联合成员与 kind 一致；操作数编号在当前帧范围内。
     * @post dst 持有 64 位值：立即数按位模式装载，结果/槽按 QWORD 从栈读取；
     *       不写入内存。
     *
     * @par Algorithm
     * 按 OperandKind 分派：Immediate 直接 mov 立即数；Result/Slot 用
     * result_offset/slot_offset 生成 [rbp+disp] 的 QWORD 读。栈上值统一以 64 位
     * 规范表示保存，窄类型在运算阶段再截取低 32 位或做符号/零扩展。
     * @see x86_64::emit_inst, x86_64::store_result
     */
    CodeResult<void> load_operand(
        const Operand& operand,
        Reg dst,
        const StackFrame& frame
    );

    /**
     * @brief 把结果寄存器中的 64 位值写回指令对应的结果槽。
     * @param id 产生结果的指令编号，必须 id.index < frame.result_count。
     * @param src 持有结果的寄存器（当前调用点固定为 Rax）。
     * @param frame 当前函数栈帧。
     * @post [rbp + result_offset(id)] 被写入 src 的 64 位值。函数无错误返回值；
     *       前置条件由 StackFrame::result_offset 的 assert 在 Debug 构建检查。
     */
    void store_result(
        InstId id,
        Reg src,
        const StackFrame& frame
    );

    /**
     * @brief 把一条 IRInst 降低为 MInst 序列并写回结果槽。
     * @param fn 所属函数，用于 unpack_operand 和指令表查询。
     * @param id 当前指令编号；同时是结果槽编号。
     * @param frame 已确定的栈帧布局。
     * @return 成功 Ok()；遇到已知但本后端未实现的 IR 操作码返回 unsupported(inst.op)；
     *         操作码无效或缺少操作数类型时返回 std::errc::invalid_argument。
     * @pre 指令满足 IR verifier 的操作数与标签约束；fn.unpack_operand 能解析其
     *      packed 操作数；Ret/RetNoValue 要求当前函数帧已建立。
     * @post 非终结指令若按 IROpcodeInfo::has_result 产生结果，则其 64 位结果写入
     *       result_offset(id)，成为后续指令可读取的规范值；Ret/RetNoValue 在该
     *       指令处发射 epilogue。可能向 out_ 追加若干行汇编。
     *
     * @par Algorithm
     * 1. RetNoValue 直接尾声返回；Jmp/Label 只发射控制流，不产生结果。
     * 2. 其余指令先把 lhs 装入 rax；BrZero 用 test rax,rax + je 跳到 rhs 标签；
     *    Ret 在值已装入 rax 后发射尾声。
     * 3. 有 rhs 时：StoreSlot 特殊处理为把 rax 写入 rhs 指定的槽并立即返回；
     *    其他指令把 rhs 装入 rcx。按 int_type 选择 EAX/ECX（32 位）或 RAX/RCX
     *    （64 位），再选有符号/无符号指令执行运算。
     * 4. 除法：有符号用 cdq/cqo + idiv，无符号用 xor edx,edx + div；余数从 edx
     *    移到 eax（Rem）。比较用 cmp + setcc + movzx eax, al。
     * 5. 写回结果前，I32 且非 LogicNot 的结果发射 cdqe 符号扩展；U32 保持写 EAX
     *    自然清零的高 32 位，得到 64 位规范值，再 store_result。
     *
     * @par 有符号/无符号与位宽
     * 写目标 32 位寄存器会清零高 32 位；I32 需要 cdqe 恢复符号以维持栈上 64 位
     * 规范表示，U32 则保持零扩展。除法和比较的 signed 版本由 int_type 是否为
     * U32/U64 选择。乘法的低半位结果对有/无符号相同，因此统一用 imul。LogicNot
     * 测试完整 rax 以覆盖 64 位输入，结果只可能是 0/1，不需要 cdqe。
     *
     * @par 错误传播
     * 已知但未实现的 IR 操作码通过 ir_opcode_info 判定后返回 unsupported（类别
     * 为 "unsupported"）；无法识别的操作码走 invalid_argument。错误沿 TRY_VOID
     * 传播到 generate，已写出的指令不回滚。
     *
     * @warning 不执行除零、溢出或 INT_MIN/-1 检查；这些应在 IR 生成/求值阶段
     *          处理，否则会生成运行时陷阱（如 idiv）。
     * @see x86_64::load_operand, x86_64::store_result, x86_64::emit
     */
    CodeResult<void> emit_inst(
        const IRFunction& fn,
        InstId id,
        const StackFrame& frame
    );

    /**
     * @brief 建立新的栈帧并分配 frame_size 字节局部空间。
     * @param frame_size 已按 stack_alignment 对齐的帧大小，不超过 INT32_MAX。
     * @pre 进入函数时 rsp % 16 == 8（call 压入返回地址）；frame_size 为 16 的
     *      倍数（layout_frame 保证），因此 push rbp 后 rsp % 16 == 0，sub 后仍对齐。
     * @post 保存调用者的 rbp，rbp 指向保存的旧 rbp，rsp 下移 frame_size；之后
     *       [rbp - 8*(k+1)] 等偏移可用。frame_size 为 0 时不发射 sub。
     *
     * @par 为什么先 push rbp 再 mov
     * x86-64 栈向低地址增长，本后端的槽/结果偏移都是相对 rbp 的负偏移。保存
     * rbp 之后，rbp 指向旧 rbp，帧内首个槽位于 rbp-8；leave 会恢复 rsp 和 rbp。
     * ABI 要求 call 指令执行时 rsp 16 字节对齐，所以帧大小必须向上对齐。
     *
     * @warning 断言只在 Debug 构建生效；release 下依赖 layout_frame 的范围检查。
     *          尚未保存任何 callee-saved 寄存器（当前只使用 rax/rcx/rdx）。
     */
    void emit_prologue(std::size_t frame_size);

    /**
     * @brief 恢复调用者栈帧并返回；返回值由调用方事先放入 rax。
     * @pre 当前 rbp/rsp 仍对应 emit_prologue 建立的帧（中途没有破坏 rsp）。
     * @post `leave` 等价于 mov rsp, rbp; pop rbp，随后 `ret` 弹出返回地址；
     *       rax 保持调用前内容（Ret 路径已装入返回值，RetNoValue 不设置）。
     */
    void emit_epilogue();

    /**
     * @brief 打印 Intel 语法的基址+位移内存操作数 `[base+disp]`。
     * @param base 基址寄存器（调用点固定为 rbp）。
     * @param disp rbp 相对位移；负值表示栈帧内更低地址，0 时不打印符号。
     * @pre base 为有效寄存器；不打印大小前缀，大小由调用方根据另一操作数决定。
     * @post 只向 out_ 写入地址表达式，不换行。
     */
    void emit_address(Reg base, std::int32_t disp);

    /**
     * @brief 把 System V 整数参数寄存器中的值存入各自形参槽。
     * @param fn 当前函数；只读取 param_types() 的数量。
     * @param frame 已布局栈帧，前 n 个槽必须保留给形参。
     * @return 成功 Ok()；参数个数超过 platform.max_reg_args 时返回
     *         std::errc::operation_not_supported（当前不实现栈参数）。
     * @pre fn.param_types().size() <= frame.slot_count，且 IRBuilder 已按声明顺序
     *      把形参类型放在 slot_types_ 前部、lower_function 把第 i 个形参绑定到 SlotId i。
     * @post 第 i 个参数位于 [rbp - 8*(i+1)]，即槽 i；不设置返回值。
     *
     * @par ABI 顺序
     * 第 0..5 个整数参数依次来自 kDefaultPlatform.arg_regs：rdi、rsi、rdx、rcx、
     * r8、r9；返回值走 rax（由 Ret 路径保证）。调用者负责在 call 前对齐 rsp，
     * 本函数只搬移已在寄存器中的值。
     *
     * @warning 尚未实现第 7 个及以后的整数参数（栈上传参）、shadow space 或变参
     *          寄存器保存；在 Win64 目标上 max_reg_args 为 4，但其余 ABI 细节也
     *          尚未接入。
     */
    CodeResult<void> store_parameters(
        const IRFunction& fn,
        const StackFrame& frame
    );
    

    /**
     * @brief 按 OperandMode 把一条 MInst 格式化为一行 GNU as Intel 语法汇编。
     * @param inst 目标指令；字段含义由 mode 决定。
     * @pre inst.dst/src 在需要的模式下是有效寄存器；Label 模式下 current_function_
     *      已设置为当前函数名；内存模式下位移已放入 reserved。
     * @post 向 out_ 写入四个空格缩进的操作码、操作数和换行；内存操作数按访问
     *       宽度加 `BYTE/WORD/DWORD/QWORD PTR` 前缀；标签打印为
     *       `.L<current_function_>_<imm>`。
     *
     * @par 为什么这样打印
     * GNU as 的 `.intel_syntax noprefix` 让寄存器无需 `%`、立即数无需 `$`；内存
     * 操作数必须显式给出大小前缀，而 MInst 没有单独宽度字段，因此从寄存器
     * 操作数的 reg_size() 推导。标签使用 `.L` 局部符号，链接后不进入符号表调整。
     *
     * @warning 不校验 Opcode 与 OperandMode 的一致性；工厂和 emit_inst 是唯一
     *          预期的构造者。current_function_ 为空时标签会退化成 `.L_<id>`。
     * @see x86_64::emit_inst, opcode_spelling, ptr_prefix_by_size
     */
    void emit(const MInst& inst);

    /// 当前正在发射的函数名，借用 IRFunction::name()；仅用于拼接 `.L` 标签，需在发射期间有效。
    std::string_view current_function_;
    /// 汇编文本输出流；由调用方拥有，x86_64 不关闭也不刷新它。
    std::ostream& out_;
};
} // namespace codegen
