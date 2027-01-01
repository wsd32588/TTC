/**
 * @file stack_frame.hpp
 * @brief x86-64 栈帧布局：把槽位和指令结果编号映射为 rbp 相对偏移。
 *
 * StackFrame 只记录帧大小与两个计数，不持有 IR 或源码数据。布局以 8 字节
 * 为单位：先依次放 slot_count 个普通槽（形参与局部变量），再按下标放
 * result_count 个指令结果槽。slot_offset()/result_offset() 给出负的 rbp
 * 相对偏移，与 emit_prologue 建立的 `push rbp; mov rbp, rsp; sub rsp, frame_size`
 * 对应。
 *
 * @par 数据所有权
 * StackFrame 是纯值对象，不拥有 IRFunction、操作数或任何名字；x86_64::
 * emit_function 为每个函数临时构造一个，随函数发射结束丢弃。layout_frame
 * 的输入是两个计数和对齐值，输出按值拷贝。
 *
 * @par 与其他模块的关系
 * 输入计数来自 IRFunction::slot_count() 与指令表长度，alignment 来自
 * Platform::stack_alignment。x86_64 在 load_operand、store_result、
 * store_parameters 和 StoreSlot 发射时查询这些偏移。本文件不读取 IR 内容，
 * 也不发射汇编。
 *
 * @par 设计约束
 * - 每个槽/结果固定 8 字节。窄整数以 64 位规范值存放，载入与运算时再按
 *   IRIntType 截断或扩展；这不是 C 对象的真实大小/对齐，不能直接用于取地址
 *   的局部对象布局。
 * - 槽 0 起依次是形参（IRFunction::set_signature 把形参类型放在 slot_types_
 *   前部）和局部变量，因此第 i 个形参正好落在槽 i；后端按这一约定落栈。
 * - 结果槽直接以指令的 InstId 为下标，因此不产生结果的指令（StoreSlot、
 *   Label、分支、Ret 等）也会留下 8 字节空洞。这换来了 InstId 到偏移的 O(1)
 *   映射，不需要额外的结果编号表；当前约定 result_count 为指令数减一。
 * - frame_size 按 alignment 向上对齐并限制在 int32 范围内，从而 rbp 相对偏移
 *   可以放进 MInst 的 32 位位移字段。alignment 必须是 2 的幂。
 */

#pragma once

#include <cstdint>
#include <cassert>
#include <bit>
#include "lib/result.hpp"
#include "ir/id.hpp"
/**
 * @brief 一个函数已确定的栈帧布局，供发射阶段查询 rbp 相对偏移。
 *
 * @par 不变量
 * slot_count/result_count 由 layout_frame 校验；查询的下标必须分别小于二者。
 * frame_size 已按平台栈对齐向上取整，且不超过 INT32_MAX。Debug 构建中
 * result_offset/slot_offset 用 assert 检查下标，Release 下由调用方保证。
 */
struct StackFrame {
    std::size_t frame_size{};    ///< 对齐后的栈帧字节数（不含 push rbp 压入的 8 字节）。
    std::size_t slot_count{};    ///< 普通槽数量，含形参槽和局部变量槽。
    std::size_t result_count{};  ///< 结果槽数量；每个结果按 InstId 预留一个 8 字节槽。

    /**
     * @brief 计算指令结果槽的 rbp 相对偏移。
     * @param id 产生结果的指令编号（同时是结果槽下标）。
     * @return 负偏移 -8 * (slot_count + id.index + 1)：结果区位于所有普通槽之后。
     * @pre id.valid() 且 id.index < result_count；非结果指令的编号也占位。
     */
    [[nodiscard]]
    std::int64_t result_offset(InstId id) const noexcept {
        assert(id.valid() && id.index < result_count);

        return -8 * (static_cast<std::int64_t>(slot_count) +
                    static_cast<std::int64_t>(id.index)
                    + 1);
    }

    /**
     * @brief 计算普通槽的 rbp 相对偏移。
     * @param id 槽编号；形参按声明顺序占前几个槽。
     * @return 负偏移 -8 * (id.index + 1)，槽 0 位于 [rbp-8]。
     * @pre id.valid() 且 id.index < slot_count。
     */
    std::int64_t slot_offset(SlotId id) const noexcept {
        assert(id.valid() && id.index < slot_count);

        return -8 * (static_cast<std::int64_t>(id.index) + 1);
    }

};

/**
 * @brief 把 size 向上取整到 alignment 的倍数。
 * @param size 原始字节数。
 * @param alignment 对齐字节数，必须是非零的 2 的幂。
 * @return 不小于 size 的最小 alignment 倍数。
 * @pre alignment 非零且为 2 的幂；调用方保证 size + alignment - 1 不溢出。
 * @note 该函数只用掩码运算，不检查参数；layout_frame 已用 has_single_bit
 *       验证对齐。
 */
constexpr std::size_t align_up(
    std::size_t size,
    std::size_t alignment
) noexcept {
    
    return (size + alignment - 1) & ~(alignment - 1);
}

/**
 * @brief 根据槽数、结果数和栈对齐计算一个函数的栈帧。
 * @param slot_count 形参与局部槽总数。
 * @param result_count 结果槽数（调用方按指令数减一预留）。
 * @param alignment 栈对齐字节数，必须是 2 的幂；x86-64 使用 16。
 * @return 成功返回带完整计数的 StackFrame；alignment 非 2 的幂返回
 *         std::errc::invalid_argument；槽位总和超出 int32 可表示范围返回
 *         std::errc::result_out_of_range。
 * @post frame_size 覆盖 (slot_count + result_count) * 8 字节并按 alignment
 *       对齐，且不超过 INT32_MAX；因此两个 offset 查询可安全窄化为 int32_t。
 *
 * @par Algorithm
 * 先把 INT32_MAX 向下对齐，算出最多可容纳的 8 字节槽数；检查两个计数的和
 * 不超过该上限（先比较与上限的差，避免相加溢出），再对原始字节数做对齐。
 * 因为原始大小不超过对齐后的上限，最终 frame_size 仍在 int32 范围内。
 *
 * @par Complexity
 * 时间与空间均为 O(1)。
 *
 * @warning 本函数不验证 slot_count/result_count 是否与真实 IR 一致，也不按
 *          类型大小/对齐分配槽位；这些由调用方与当前固定 8 字节槽约定决定。
 * @see StackFrame, x86_64::emit_prologue
 */
inline CodeResult<StackFrame> layout_frame(
    std::size_t slot_count,
    std::size_t result_count,
    std::size_t alignment
) noexcept {
    if (!std::has_single_bit(alignment)) {
        return std::make_error_code(std::errc::invalid_argument);
    }

    constexpr std::size_t slot_size = 8;
    constexpr std::size_t limit =
        std::numeric_limits<std::int32_t>::max();

    const auto max_frame = limit & ~(alignment - 1);
    const auto max_slots = max_frame/ slot_size;

    if (slot_count > max_slots ||
        result_count > max_slots - slot_count) {
        return std::make_error_code(std::errc::result_out_of_range);
    }

    const auto raw_size = (slot_count + result_count) * slot_size;
    const auto frame_size = align_up(raw_size, alignment);
    StackFrame res{
        .frame_size = frame_size,
        .slot_count = slot_count,
        .result_count = result_count
    };
    return CodeResult<StackFrame>::Ok(res);
}

