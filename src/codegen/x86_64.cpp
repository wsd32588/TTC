/**
 * @file x86_64.cpp
 * @brief x86-64 后端实现：IRInst → MInst → GNU as Intel 语法文本。
 *
 * 每个 IR 函数依次经过 layout_frame 确定栈帧、emit_prologue 建立 rbp 帧、
 * store_parameters 把寄存器参数落到前几个槽、emit_inst 逐条降低 IR 指令。
 * 汇编按 Intel 语法（目标在前、`QWORD PTR` 等大小前缀）打印到调用方的流。
 *
 * @par 数据所有权
 * 后端不拥有模块或源码：IRModule/IRFunction 以 const 引用传入，函数名和标签
 * 只保存 string_view 借用；current_function_ 指向 fn.name()，需在函数发射期间
 * 有效。生成的文本直接写入 x86_64 构造时绑定的 std::ostream，后端不缓存整份
 * 汇编；调用方（CLI）用临时流保证失败时不输出半成品。
 *
 * @par 与其他模块的关系
 * 输入是 IRBuilder/IRModule 提供的已降低整数 IR；栈帧布局来自 stack_frame.hpp，
 * 目标 ABI 常量来自 platform/platform.hpp，MInst 打印由 emit() 完成。本文件不做
 * 语义检查、常量折叠、死代码消除或 IR 验证：Front-end/Eval 负责在 IR 形成前
 * 处理除零与溢出等可诊断错误，IR verifier 负责接受或拒绝非法模块。
 *
 * @par 设计约束与当前边界
 * - 面向 x86-64 Linux System V ABI：整数参数 rdi、rsi、rdx、rcx、r8、r9，返回
 *   rax，rbp 帧指针；仅支持寄存器实参（超过 platform.max_reg_args 返回不支持），
 *   尚无第 7 个及以后的栈参数、函数调用、callee-saved 保存与优化。
 * - 栈上所有值固定 8 字节，按 IRIntType 在运算时选取 32/64 位寄存器；I32
 *   结果（LogicNot 的 0/1 结果除外）写回前用 cdqe 恢复符号，U32 依赖写 32 位
 *   寄存器清零高半部分。
 * - 标签名为 `.L<函数名>_<标签下标>`；标签下标由 IRFunction 按函数分配，函数名
 *   作为前缀避免不同函数间冲突，因此要求模块内函数名互异。
 * - 汇编文本按线性顺序发射；错误路径不回滚已写入流的内容，由调用方丢弃缓冲。
 */

#include "codegen/x86_64.hpp"
#include "lib/unsupported.hpp"

#include "codegen/stack_frame.hpp"
#include "platform/platform.hpp"

#include <ostream>
#include <system_error>



namespace codegen {
// 独立调试占位：向流写入两行固定文本。当前 generate() 不调用它，头文件也没有
// 声明它；它不属于正式发射路径。
void dump(std::ostream& os) {
    os << "line 1\n" << "line 2\n";
}

/**
 * @brief 打印 GNU as Intel 语法的基址+位移内存操作数 `[base+disp]`。
 * @param base 基址寄存器（调用点固定为 rbp）。
 * @param disp rbp 相对位移，负值表示栈帧内更低地址；0 时不打印符号。
 * @pre base 为有效寄存器；不打印大小前缀，大小由调用方按另一操作数决定。
 * @post 只向 out_ 写入地址表达式，不换行。
 */
void x86_64::emit_address(Reg base, std::int32_t disp) {
    out_ << '[' << reg_str(base);
    if (disp > 0) out_ << '+';
    if (disp != 0) out_ << disp;
    out_ << ']';
}

/**
 * @brief 按 OperandMode 把一条 MInst 格式化为一行 GNU as Intel 语法汇编。
 * @param inst 目标指令；字段含义由 mode 决定。
 * @pre inst.dst/src 在需要的模式下是有效寄存器；Label 模式下 current_function_
 *      已设置为当前函数名；内存模式下位移已放入 reserved。
 * @post 向 out_ 写入四个空格缩进的操作码、操作数和换行；内存操作数按访问宽度
 *       加 `BYTE/WORD/DWORD/QWORD PTR` 前缀；标签打印为
 *       `.L<current_function_>_<imm>`。
 *
 * @par 为什么这样打印
 * GNU as 的 `.intel_syntax noprefix` 让寄存器无需 `%`、立即数无需 `$`；内存
 * 操作数必须显式给出大小前缀，而 MInst 没有单独宽度字段，因此从寄存器操作数
 * 的 reg_size() 推导。标签使用 `.L` 局部符号，链接后不进入符号表调整。
 *
 * @warning 不校验 Opcode 与 OperandMode 的一致性；工厂和 emit_inst 是唯一预期
 *          的构造者。current_function_ 为空时标签会退化成 `.L_<id>`。
 * @see x86_64::emit_inst, opcode_spelling, ptr_prefix_by_size
 */
void x86_64::emit(const MInst& inst) {
    out_ << "    " << opcode_spelling(inst.op);

    switch (inst.mode) {
    case OperandMode::None:
        break;
    case OperandMode::Reg:
        out_ << ' ' << reg_str(inst.dst);
        break;

    case OperandMode::RegReg:
        out_ << ' ' << reg_str(inst.dst)
             << ", " << reg_str(inst.src);
        break;

    case OperandMode::ImmReg:
        out_ << ' ' << reg_str(inst.dst)
             << ", " << inst.imm;
        break;
    case OperandMode::RegMem:
        out_ << ' ' << reg_str(inst.dst)
            << ", " << reg_ptr_prefix(inst.dst);
        emit_address(inst.src, inst.reserved);
        break;

    case OperandMode::MemReg:
        out_ << ' ' << reg_ptr_prefix(inst.src);
        emit_address(inst.dst, inst.reserved);
        out_ << ", " << reg_str(inst.src);
        break;
    case OperandMode::Label:
        out_ << " .L" << current_function_ << '_' << inst.imm;
        break;
    }
    out_ << '\n';
}

/**
 * @brief 把 System V 整数参数寄存器中的值存入各自形参槽。
 * @param fn 当前函数；只读取 param_types() 的数量。
 * @param frame 已布局栈帧，前 n 个槽必须保留给形参。
 * @return 成功 Ok()；参数个数超过 platform.max_reg_args 时返回
 *         std::errc::operation_not_supported（当前不实现栈参数）。
 * @pre fn.param_types().size() <= frame.slot_count，且 IRBuilder 已按声明顺序把
 *      形参类型放在 slot_types_ 前部、lower_function 把第 i 个形参绑定到 SlotId i。
 * @post 第 i 个参数位于 [rbp - 8*(i+1)]，即槽 i；不设置返回值。
 *
 * @par ABI 顺序
 * 第 0..5 个整数参数依次来自 kDefaultPlatform.arg_regs：rdi、rsi、rdx、rcx、r8、
 * r9；返回值走 rax（由 Ret 路径保证）。调用者负责在 call 前对齐 rsp，本函数只
 * 搬移已在寄存器中的值。
 *
 * @warning 尚未实现第 7 个及以后的整数参数（栈上传参）、shadow space 或变参
 *          寄存器保存；在 Win64 目标上 max_reg_args 为 4，但其余 ABI 细节也未接入。
 */
CodeResult<void> x86_64::store_parameters(
    const IRFunction& fn,
    const StackFrame& frame
) {
    const auto params = fn.param_types();
    const auto& platform = kDefaultPlatform;

    // 当前只支持寄存器传参；第 7 个及以后的整数参数需要经栈传递，尚未实现，
    // 直接报不支持，避免静默生成错误的调用约定。
    if (params.size() > platform.max_reg_args) {
        return std::make_error_code(
            std::errc::operation_not_supported
        );
    }

    // 参数 i 对应第 i 个 arg_regs（System V：rdi,rsi,rdx,rcx,r8,r9），并存入
    // SlotId i，即 [rbp - 8*(i+1)]。IRBuilder 已保证形参槽位于最前面。
    // 这里按 64 位搬移整个参数寄存器；形参窄于 64 位时，高位的规范表示由后续
    // LoadSlot 的 32 位读取及 cdqe/零扩展负责。
    for (size_t i = 0; i < params.size(); ++i) {
        const Reg src = platform.arg_regs[i];
        const SlotId slot{static_cast<std::uint32_t>(i)};
        const auto offset = frame.slot_offset(slot);
        emit(MInst::Mov(
            Reg::Rbp,
            static_cast<std::int32_t>(offset),
            src
        ));
    }

    return CodeResult<void>::Ok();
}

/**
 * @brief 生成整个模块的汇编文本。
 * @param module 已生成的 IR 模块；按 functions() 顺序逐个发射，不修改。
 * @return 成功 Ok()；任一函数失败时返回首个错误（见 emit_function/emit_inst）。
 * @pre 模块满足 IR verifier 不变量（函数非空、最后一条为无结果终止指令、操作数
 *      编号和标签在作用域内），且函数名在模块内唯一。
 * @post 成功时 out_ 依次包含文件头、所有函数、GNU-stack 段；失败时已写入的
 *       部分文本不回滚。
 *
 * @par 输出结构
 * 文件头 `.intel_syntax noprefix` 与 `.text`；每个函数由 emit_function 输出
 * `.globl`、符号标签和函数体；末尾 `.section .note.GNU-stack,"",@progbits`
 * 告诉链接器栈不可执行。错误通过 TRY_VOID 传播，遇到第一个失败立即停止。
 *
 * @warning 不调用 verify()；直接传入非法 IR 可能触发 StackFrame 的 assert 或
 *          产生无法汇编的输出。当前固定输出 GNU/Linux 段信息，未按 Platform
 *          的 has_gnu_stack_note 选择。
 */
CodeResult<void> x86_64::generate(const IRModule& module) {
    // 文件级语法与段选择；GNU as 的 Intel 语法让寄存器不加 %、立即数不加 $。
    out_ << ".intel_syntax noprefix\n.text\n";
    for (const auto& func : module.functions()) {
        TRY_VOID(emit_function(func));
    }
    // 标记栈不可执行，避免链接器给出可执行栈警告；当前不检查平台标志。
    out_ << ".section .note.GNU-stack,\"\",@progbits\n";
    return CodeResult<void>::Ok();
}

/**
 * @brief 为一个 IRFunction 计算帧并发射 prologue、参数和全部指令。
 * @param fn 已降低的函数；名字借用自 fn.name()，槽数与指令数决定帧大小。
 * @return 成功 Ok()；layout_frame 或任一指令发射失败时返回错误。
 * @pre fn.instructions() 非空，且最后一条指令是无结果的终结指令（Ret、RetNoValue
 *      或 Jmp）；fn.param_types().size() 等于形参槽数，且这些槽位于 0..n-1。
 * @post 已向 out_ 写入 `.globl`、函数符号标签、prologue、参数存储和按指令顺序
 *       排列的函数体；current_function_ 仍指向 fn.name() 的借用。
 *
 * @par Algorithm
 * 以 slot_count() 和 instructions().size()-1 调用 layout_frame：结果槽数取指令
 * 数减一，因为最后一条终结指令不产生结果，而结果槽直接按 InstId 编号。然后
 * 输出函数符号、prologue、把前 n 个参数从参数寄存器搬进对应槽，最后按 InstId
 * 顺序逐条调用 emit_inst；Label 和分支也在同一次线性扫描中发射。
 *
 * @warning 不调用 IR verifier，也不检查空指令表；不符合前置条件的模块可能触发
 *          断言或产生错误标签/偏移。当前所有函数都导出为 `.globl`，IRFunction
 *          还没有 static/内部链接信息。
 */
CodeResult<void> x86_64::emit_function(const IRFunction& fn) {
    const auto insts = fn.instructions();

    current_function_ = fn.name();
    // 最后一条指令必须是无结果的终结指令，所以指令数减一即结果槽数量。
    const auto frame = TRY(layout_frame(
        fn.slot_count(),
        insts.size() - 1,
        kDefaultPlatform.stack_alignment
    ));

    // 所有函数都以 .globl 导出；IR 目前不携带 static/内部链接信息。
    out_ << ".globl " << fn.name() << '\n';
    out_ << fn.name() << ":\n";
     
    emit_prologue(frame.frame_size);

    TRY_VOID(store_parameters(fn, frame));

    // Label 与分支和普通指令在同一次线性扫描中发射；函数不再额外补 ret，
    // 因为 IR 的终结指令已经覆盖所有路径。
    for (std::uint32_t i = 0; i < insts.size(); ++i) {
        TRY_VOID(emit_inst(fn, InstId{i}, frame));
    }

    return CodeResult<void>::Ok();
}

/**
 * @brief 把一个 IR 操作数的值以 64 位形式装入指定寄存器。
 * @param operand 已完成 unpack 的操作数；kind 只能是 Immediate、Result 或 Slot。
 * @param dst 目标寄存器（调用点使用 Rax 或 Rcx）。
 * @param frame 当前函数栈帧，用于把 InstId/SlotId 换成 rbp 偏移。
 * @return 成功 Ok()；kind 为其他值（如 Label/Constant/Invalid）时返回
 *         std::errc::invalid_argument。
 * @pre operand 的联合成员与 kind 一致；操作数编号在当前帧范围内。
 * @post dst 持有 64 位值：立即数按位模式装载，结果/槽按 QWORD 从栈读取；不写入内存。
 *
 * @par Algorithm
 * 按 OperandKind 分派：Immediate 直接 mov 立即数；Result/Slot 用 result_offset/
 * slot_offset 生成 [rbp+disp] 的 QWORD 读。栈上值统一以 64 位规范表示保存，
 * 窄类型在运算阶段再截取低 32 位或做符号/零扩展。
 * @see x86_64::emit_inst, x86_64::store_result
 */
CodeResult<void> x86_64::load_operand(
    const Operand& operand,
    Reg dst,
    const StackFrame& frame
) {
    switch (operand.kind) {
        case OperandKind::Immediate:
            // Mov 以有符号十进制打印立即数，保留完整的 64 位位模式。
            emit(MInst::Mov(dst, static_cast<std::int64_t>(operand.imm)));
            return CodeResult<void>::Ok();

        case OperandKind::Result:
            emit(MInst::Mov(
                dst,
                Reg::Rbp,
                static_cast<std::int32_t>(
                    frame.result_offset(operand.result)
                )
            ));
            return CodeResult<void>::Ok();
        case OperandKind::Slot:
            emit(MInst::Mov(
                dst,
                Reg::Rbp,
                static_cast<std::int32_t>(
                    frame.slot_offset(operand.slot)
                )
            ));
            return CodeResult<void>::Ok();
        default:
            // Label/Constant/Invalid 不能作为普通值直接装入；Constant 应先在
            // IRFunction::unpack_operand 中解成 Immediate。
            return std::make_error_code(
                std::errc::invalid_argument
            );
    }
}

/**
 * @brief 把结果寄存器中的 64 位值写回指令对应的结果槽。
 * @param id 产生结果的指令编号，必须 id.index < frame.result_count。
 * @param src 持有结果的寄存器（当前调用点固定为 Rax）。
 * @param frame 当前函数栈帧。
 * @post [rbp + result_offset(id)] 被写入 src 的 64 位值。函数无错误返回值；
 *       前置条件由 StackFrame::result_offset 的 assert 在 Debug 构建检查。
 */
void x86_64::store_result(
    InstId id,
    Reg src,
    const StackFrame& frame
) {
    emit(MInst::Mov(Reg::Rbp,
        static_cast<std::int32_t>(frame.result_offset(id)),src)
    );
}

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
 *       result_offset(id)，成为后续指令可读取的规范值；Ret/RetNoValue 在该指令
 *       处发射 epilogue。可能向 out_ 追加若干行汇编。
 *
 * @par Algorithm
 * 1. RetNoValue 直接尾声返回；Jmp/Label 只发射控制流，不产生结果。
 * 2. 其余指令先把 lhs 装入 rax；BrZero 用 test rax,rax + je 跳到 rhs 标签；
 *    Ret 在值已装入 rax 后发射尾声。
 * 3. 有 rhs 时：StoreSlot 特殊处理为把 rax 写入 rhs 指定的槽并立即返回；其他
 *    指令把 rhs 装入 rcx。按 int_type 选择 EAX/ECX（32 位）或 RAX/RCX（64 位），
 *    再选有符号/无符号指令执行运算。
 * 4. 除法：有符号用 cdq/cqo + idiv，无符号用 xor edx,edx + div；余数从 edx
 *    移到 eax（Rem）。比较用 cmp + setcc + movzx eax, al。
 * 5. 写回结果前，I32 且非 LogicNot 的结果发射 cdqe 符号扩展；U32 保持写 EAX
 *    自然清零的高 32 位，得到 64 位规范值，再 store_result。
 *
 * @par 有符号/无符号与位宽
 * 写目标 32 位寄存器会清零高 32 位；I32 需要 cdqe 恢复符号以维持栈上 64 位规范
 * 表示，U32 则保持零扩展。除法和比较的 signed 版本由 int_type 是否为 U32/U64
 * 选择。乘法的低半位结果对有/无符号相同，因此统一用 imul。LogicNot 测试完整
 * rax 以覆盖 64 位输入，结果只可能是 0/1，不需要 cdqe。
 *
 * @par 错误传播
 * 已知但未实现的 IR 操作码通过 ir_opcode_info 判定后返回 unsupported（类别为
 * "unsupported"）；无法识别的操作码走 invalid_argument。错误沿 TRY_VOID 传播
 * 到 generate，已写出的指令不回滚。
 *
 * @warning 不执行除零、溢出或 INT_MIN/-1 检查；这些应在 IR 生成/求值阶段处理，
 *          否则会生成运行时陷阱（如 idiv）。
 * @see x86_64::load_operand, x86_64::store_result, x86_64::emit
 */
CodeResult<void> x86_64::emit_inst(
    const IRFunction& fn,
    InstId id,
    const StackFrame& frame
) {
    const IRInst& inst = fn.instructions()[id.index];

    // 无值返回没有操作数；不设置返回值，调用者应按 void 忽略 rax。
    if (inst.op == IROpcode::RetNoValue) {
        emit_epilogue();
        return CodeResult<void>::Ok();
    }

    // 无条件跳转和标签定义只影响控制流；标签按下标在当前函数内命名。
    if (inst.op == IROpcode::Jmp) {
        emit(MInst::Jmp(inst.lhs.label));
        return CodeResult<void>::Ok();
    }

    if (inst.op == IROpcode::Label) {
        out_ << ".L" << current_function_
            << '_' << inst.lhs.label.index << ":\n";
        return CodeResult<void>::Ok();
    }

    // 操作数在栈上统一保存为 64 位。运算时才选取对应宽度的子寄存器。
    TRY_VOID(load_operand(fn.unpack_operand(inst.lhs_kind, inst.lhs), Reg::Rax, frame));
    if (inst.op == IROpcode::BrZero) {
        // 栈上的 I32 已符号扩展、U32 已零扩展，完整 rax 的零/非零判断对
        // 32 位和 64 位输入都成立。
        emit(MInst::Test(Reg::Rax, Reg::Rax));
        emit(MInst::Je(inst.rhs.label));
        return CodeResult<void>::Ok();
    }
    if (inst.op == IROpcode::Ret) {
        // 返回值已在 rax；恢复调用者栈帧并返回。main 自然结束由 IRBuilder
        // 补成 ret 0，因此这里不需要特判 main。
        emit_epilogue();
        return CodeResult<void>::Ok();
    }
    if (inst.rhs_kind != OperandKind::Invalid) {
        if (inst.op == IROpcode::StoreSlot) {
            // StoreSlot 的 lhs 是待存值（已在 rax），rhs 是目的槽；不产生结果，
            // 因此立即返回，不进入下方的二元运算和 store_result。
            const auto offset = frame.slot_offset(inst.rhs.slot);
            emit(MInst::Mov(
                Reg::Rbp,
                static_cast<std::int32_t>(offset),
                Reg::Rax));
            return CodeResult<void>::Ok();
        }
        // 其余二元指令把 rhs 装入 rcx；窄类型后面只取低 32 位。
        TRY_VOID(load_operand(fn.unpack_operand(inst.rhs_kind, inst.rhs), Reg::Rcx, frame));
    }

    // int_type 是该指令操作数/结果的整数类型（整数提升或通常算术转换后的
    // I32/U32/I64/U64），不是固定的机器宽度。narrow 选择 32 位子寄存器，
    // is_unsigned 选择无符号指令。
    const bool narrow =
        inst.int_type == IRIntType::I32 ||
        inst.int_type == IRIntType::U32;
    const bool is_unsigned =
        inst.int_type == IRIntType::U32 ||
        inst.int_type == IRIntType::U64;
    const Reg acc = narrow ? Reg::Eax : Reg::Rax;
    const Reg rhs = narrow ? Reg::Ecx : Reg::Rcx;
    switch (inst.op) {
    case IROpcode::Add:
        emit(MInst::Add(acc, rhs));
        break;
    case IROpcode::Sub:
        emit(MInst::Sub(acc, rhs));
        break;
    case IROpcode::Mul:
        // 32/64 位低半积对有符号和无符号相同，统一使用双操作数 imul。
        emit(MInst::Imul(acc, rhs));
        break;
    case IROpcode::Div:
    case IROpcode::Rem:
        // 被除数是 EDX:EAX 或 RDX:RAX。无符号除法先用 xor edx, edx 把高半部分
        // 清零再 div；有符号除法先用 cdq/cqo 把累加器符号扩展到高半部分再 idiv。
        // 余数在 EDX/RDX，Rem 需要把它移到累加器。
        if (inst.int_type == IRIntType::U32 || inst.int_type == IRIntType::U64) {
            emit(MInst::Xor(Reg::Edx, Reg::Edx));
            emit(MInst::Div(rhs));
        } else {
            emit(narrow ? MInst::Cdq() : MInst::Cqo());
            emit(MInst::Idiv(rhs));
        }
        if (inst.op == IROpcode::Rem) {
            emit(MInst::Mov(acc, narrow ? Reg::Edx : Reg::Rdx));
        }
        break;
    case IROpcode::Neg:
        emit(MInst::Neg(acc));
        break;
    case IROpcode::BitNot:
        emit(MInst::Not(acc));
        break;
    case IROpcode::LogicNot:
        // ! 的结果是 int（0/1），但输入可能是 64 位，例如 !4294967296；
        // 因此测试完整 rax 而不是 eax，setcc 只写 al，movzx 清掉其余位。
        emit(MInst::Test(Reg::Rax, Reg::Rax));
        emit(MInst::Sete(Reg::Al));
        emit(MInst::Movzx(Reg::Eax, Reg::Al));
        break;
    case IROpcode::LoadSlot:
        // 槽总是按 64 位读出；I32/U32 只保留低 32 位并清零高半部分，
        // 随后由函数末尾的 cdqe（仅 I32）决定是否恢复符号。
        if (narrow) {
            emit(MInst::Mov(Reg::Eax, Reg::Eax));
        }
        break;
    // 比较：cmp 按 acc/rhs 的宽度设置标志；有符号比较用 setl/setle/setg/setge，
    // 无符号比较用 setb/setbe/seta/setae；setcc 只写 al，movzx 把它扩展到 eax。
    // x64_compare.def 的每行给出 IR 操作码、signed 指令名和 unsigned 指令名。
#define COMPARE(op, signed_inst, unsigned_inst) \
    case IROpcode::op: \
        emit(MInst::Cmp(acc, rhs)); \
        emit(is_unsigned    \
            ? MInst::unsigned_inst(Reg::Al)   \
            : MInst::signed_inst(Reg::Al)); \
            emit(MInst::Movzx(Reg::Eax, Reg::Al));  \
        break;
    #include "def/x64_compare.def"
    #undef COMPARE
    default:
        // ir_opcode_info 能查到说明操作码已登记但本后端还没有 lowering，
        // 用 unsupported 报出其名称；查不到则是损坏或越界的操作码。
        if (ir_opcode_info(inst.op)) return unsupported(inst.op);
        return std::make_error_code(std::errc::invalid_argument);
    }

    // I32 的规范 64 位表示要求符号扩展：写 EAX 会自动清零高 32 位，所以负数
    // 需要 cdqe 恢复符号，供后续宽运算和 test rax 使用。U32 保持零扩展；
    // LogicNot 的结果只可能是 0/1，跳过扩展。
    if (inst.int_type == IRIntType::I32 && inst.op != IROpcode::LogicNot) {
        emit(MInst::Cdqe());
    }
    store_result(id, Reg::Rax, frame);
    return CodeResult<void>::Ok();
}

/**
 * @brief 建立新的栈帧并分配 frame_size 字节局部空间。
 * @param frame_size 已按 stack_alignment 对齐的帧大小，不超过 INT32_MAX。
 * @pre 进入函数时 rsp % 16 == 8（call 压入返回地址）；frame_size 为 16 的倍数
 *      （layout_frame 保证），因此 push rbp 后 rsp % 16 == 0，sub 后仍保持对齐。
 * @post 保存调用者的 rbp，rbp 指向保存的旧 rbp，rsp 下移 frame_size；之后
 *       [rbp - 8*(k+1)] 等偏移可用。frame_size==0 时不发射 sub。
 *
 * @par 为什么先 push rbp 再 mov
 * x86-64 栈向低地址增长，本后端的槽/结果偏移都是相对 rbp 的负偏移。保存 rbp
 * 之后，rbp 指向旧 rbp，帧内首个槽位于 rbp-8；leave 会恢复 rsp 和 rbp。ABI
 * 要求 call 指令执行时 rsp 16 字节对齐，所以帧大小必须向上对齐。
 *
 * @warning 断言只在 Debug 构建生效；release 下依赖 layout_frame 的范围检查。
 *          尚未保存任何 callee-saved 寄存器（当前只使用 rax/rcx/rdx）。
 */
void x86_64::emit_prologue(std::size_t frame_size) {
    assert(frame_size <= std::numeric_limits<std::int32_t>::max());
    emit(MInst::Push(Reg::Rbp));
    emit(MInst::Mov(Reg::Rbp, Reg::Rsp));
    if (frame_size != 0) {
        emit(MInst::Sub(Reg::Rsp, static_cast<std::int32_t>(frame_size)));
    }
}

/**
 * @brief 恢复调用者栈帧并返回；返回值由调用方事先放入 rax。
 * @pre 当前 rbp/rsp 仍对应 emit_prologue 建立的帧（中途没有破坏 rsp）。
 * @post `leave` 等价于 mov rsp, rbp; pop rbp，随后 `ret` 弹出返回地址；rax
 *       保持调用前内容（Ret 路径已装入返回值，RetNoValue 不设置）。
 */
void x86_64::emit_epilogue() {
    emit(MInst::Leave());
    emit(MInst::Ret());
}
} // namespace codegen
