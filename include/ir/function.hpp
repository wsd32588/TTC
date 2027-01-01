/**
 * @file function.hpp
 * @brief IRFunction：单个函数的签名、槽表、指令流和常量池，以及操作数的压缩/解包入口。
 *
 * @par 数据所有权
 * IRFunction 持有全部函数级数据：pmr::vector<IRInst> 指令表、pmr::vector<IntegerValue>
 * 常量池、pmr::vector<TypeId> 槽类型表和 std::string 链接名。TypeId 只保存编号，
 * 不拥有 TypeTable 或源码；调用方须保证解释这些编号时对应的类型表仍然有效。
 * PackedOperand/PackedData 是值类型，不拥有常量池；Constant 操作数只在所属
 * IRFunction 内可解包。内部 pmr 容器使用默认 memory_resource，本类没有注入
 * 自定义资源的接口。
 *
 * @par 与其他模块的关系
 * IRBuilder 通过 set_signature、add_local、new_label 和 append 构造函数；
 * lower_module 成功后才把 IRFunction 交给 IRModule。dump_ir、verify 和后端
 * 只通过 instructions()/consts_size()/unpack_operand() 等接口读取，不修改对象。
 * IRFunction 不引用 IRBuilder 或源码；函数名由本对象复制保存。
 *
 * @par 设计约束
 * - 编号即下标：InstId 是 insts_ 的位置，SlotId 是 slot_types_ 的位置，
 *   ConstId 是 consts_ 的位置；LabelId 由 new_label 单调分配。编号只追加、
 *   不复用（append 失败时回滚常量池新增项），随函数内容一起移动。
 * - 指令表和槽表不提供删除、插入或重编号接口；取到的 span、引用和
 *   string_view 在后续 append/add_local/set_signature、移动或析构后失效。
 * - 大整数立即数才进入常量池；池不按值去重，同一个 64 位值可占多个条目。
 * - set_signature 会重置槽表，应在 add_local 和生成本函数指令之前调用。
 * - IRFunction 只保存 TypeId 编号，不检查它属于哪个 TypeTable；类型语义由
 *   lower_integer_type、verify 和后端按各自约定解释。
 */
#pragma once

#include "instruction.hpp"

#include <cassert>
#include <cstdint>

#include <span>
#include <vector>
#include <string_view>
#include <utility>
#include <vector>

/// 压缩后的操作数：kind 与 PackedData 成对使用，供 IRInst 存储。
///
/// 有效组合：Immediate 对应 data.imm（int32_t），Result/Slot/Label 对应同名
/// ID，Constant 对应 data.constant（常量池编号）。Invalid 表示缺失或压缩失败，
/// 此时 data 不被解释。该结构不拥有常量池，Constant 必须配合产生它的
/// IRFunction::unpack_operand 使用。
struct PackedOperand {
    OperandKind kind; ///< 操作数种类；Invalid 表示缺失或失败。
    PackedData data;  ///< 压缩后的值；有效成员由 kind 决定。
};

struct CallSite {
    std::string callee;
    std::uint32_t offset;
    std::uint32_t count;
};

class IRFunction {
public:
    /**
     * @brief 把未压缩操作数压缩为 IRInst 的存储形式，必要时写入常量池。
     *
     * @param operand 待压缩操作数；通常由 immediate/result_of/slot_of/label_of 构造。
     * @return 压缩结果；无效输入或常量池已满时返回 Invalid（其 data 不被解释）。
     * @pre operand.kind 必须是合法的未压缩种类；不能是 OperandKind::Constant，
     *      它只应出现在压缩表示中。
     * @post 成功时：能用 int32_t 符号扩展还原的 Immediate 保持 Immediate；其余
     *       Immediate 按位追加为常量池新条目并返回 Constant；Result/Slot/Label
     *       直接保留编号。失败时（池满）常量池不变。
     * @warning 本函数不是纯函数：成功压缩大整数会新增常量池条目，且不按值去重。
     *          Debug 下传入 Constant 会断言失败；关闭断言时返回 Invalid。
     * @par Complexity
     * 均摊 O(1)；常量池扩容时为 O(consts_.size())。
     * @see unpack_operand, append
     */
    [[nodiscard]] PackedOperand pack_operand(const Operand& operand) {
        if (operand.kind == OperandKind::Immediate &&
            !std::in_range<std::int32_t>(static_cast<std::int64_t>(operand.imm))
        ) {
            const ConstId id = add_constant(operand.imm);
            if (!id.valid()) {
                return {};
            }
            return {.kind = OperandKind::Constant, .data = {.constant = id}};
        }

        switch (operand.kind) {
#define OPERAND(Name, Wide, Packed, member)                         \
        case OperandKind::Name:                                    \
            return {.kind = operand.kind,                          \
                    .data = {.member = static_cast<Packed>(operand.member)}};
#include "def/operand_kind.def"
#undef OPERAND
        case OperandKind::Invalid:
            return {};
        case OperandKind::Constant:
            // Constant 只存在于压缩后的表示中，原始 Operand 没有 constant 成员。
            break;
        }
        assert(false && "pack_operand expects an unpacked operand");
        return {};
    }

    /**
     * @brief 把压缩后的 kind + PackedData 还原为未压缩的 Operand。
     *
     * @param kind 压缩后的操作数种类。
     * @param data 与 kind 配套的压缩数据。
     * @return 对应 Operand；Constant 还原为完整 64 位的 Immediate，Invalid 返回
     *         Invalid。位模式与压缩前一致（int32_t 按符号扩展）。
     * @pre kind == Constant 时，data.constant 必须指向本对象常量池中的有效条目。
     * @post 不修改本对象；返回值不引用常量池，可独立保存。
     * @warning 常量下标越界在 Debug 下断言失败，关闭断言时返回 Invalid；本函数
     *          不检查 Result/Slot/Label 编号是否落在对应表的范围内，这些由
     *          verify 或调用方检查。
     * @par Complexity
     * O(1)。
     */
    [[nodiscard]] Operand unpack_operand(OperandKind kind, const PackedData& data) const noexcept {
        switch (kind) {
        case OperandKind::Constant:
            if (data.constant.index >= consts_.size()) {
                assert(false && "ConstId out of range");
                return {};
            }
            // 常量池只是大整数的存储位置，读出来仍是完整的 64 位立即数。
            return {.imm = consts_[data.constant.index], .kind = OperandKind::Immediate};
        case OperandKind::Invalid:
            return {};
#define OPERAND(Name, Wide, Packed, member)                         \
        case OperandKind::Name:                                    \
            return {.member = static_cast<Wide>(data.member), .kind = kind};
#include "def/operand_kind.def"
#undef OPERAND
        }
        assert(false && "unknown packed operand kind");
        return {};
    }

    /**
     * @brief 在指令表末尾追加一条指令。
     *
     * @param op 操作码；InValid 和越界操作码会被拒绝。
     * @param lhs 左操作数；缺失时传 Operand{}。零元指令必须不传，一元指令只传左。
     * @param rhs 右操作数；仅二元指令传，缺失时传 Operand{}。
     * @param int_type 运算结果类型；仅对算术、比较和槽访问有意义，其他指令保存默认值。
     * @return 成功返回新指令编号（等于追加前指令表长度）；失败返回 Invalid。
     * @pre lhs/rhs 是未压缩操作数，不能是 Constant；本函数不检查 Result 是否指向
     *      更早的指令，也不检查 Slot/Label 是否有效。缺失的操作数用 Operand{}。
     * @post 成功：insts_ 恰好增加一条，编号由其在表中的位置决定；大整数立即数
     *       按需追加 0~2 个常量池条目（不去重）。失败：insts_ 与 consts_ 保持
     *       调用前的内容；右侧压缩失败时撤回本次为左侧新增的常量。
     * @par Algorithm
     * 1. 通过 ir_opcode_info 校验操作码并检查指令编号是否耗尽；
     * 2. 用 has_lhs/has_rhs 与 operand_count 比较，确定操作数个数匹配；
     * 3. 依次压缩左、右操作数，右侧失败时 consts_.resize(pool_size) 回滚左侧
     *    刚加入的常量；
     * 4. 以追加前 insts_.size() 作为新 InstId，push_back 压缩后的 IRInst。
     * @par Complexity
     * 均摊 O(1)；常量池扩容时为 O(consts_.size())；失败时 O(1) 回滚。
     * @warning 这里只保证显式返回 Invalid 的失败路径不留下半成品；容器分配
     *          失败不在返回值中表达。结构合法性（操作数种类、引用范围、终结
     *          规则）需要调用方再运行 verify。
     * @see verify, pack_operand
     */
    [[nodiscard]] InstId append(IROpcode op, Operand lhs = {}, Operand rhs = {},
                                IRIntType int_type = IRIntType::I64) {
        const IROpcodeInfo* info = ir_opcode_info(op);
        if (!info || insts_.size() >= InstId::invalid) {
            return {};
        }

        // 先检查位置再压缩。零元指令两侧都为空，一元指令只能使用左侧。
        const auto count = info->operand_count;
        const bool has_lhs = lhs.kind != OperandKind::Invalid;
        const bool has_rhs = rhs.kind != OperandKind::Invalid;
        if (count > 2 || has_lhs != (count >= 1) || has_rhs != (count == 2)) {
            return {};
        }

        const auto pool_size = consts_.size();
        PackedOperand l_res{};
        if (has_lhs) {
            l_res = pack_operand(lhs);
            if (l_res.kind == OperandKind::Invalid) {
                return {};
            }
        }

        // 二元指令的右侧压缩失败时，撤回左侧刚写入的常量。
        PackedOperand r_res{};
        if (has_rhs) {
            r_res = pack_operand(rhs);
            if (r_res.kind == OperandKind::Invalid) {
                consts_.resize(pool_size);
                return {};
            }
        }

        const InstId id{static_cast<std::uint32_t>(insts_.size())};
        insts_.push_back({
            .op = op,
            .lhs_kind = l_res.kind,
            .rhs_kind = r_res.kind,
            .int_type = int_type,
            .lhs = l_res.data,
            .rhs = r_res.data,
        });
        return id;
    }

    [[nodiscard]] CallSiteId add_call(
        std::string_view callee,
        std::span<const Operand> args
    ) {
        constexpr auto limit = std::numeric_limits<std::uint32_t>::max();

        if (callee.empty() ||
            calls_.size() >= CallSiteId::invalid ||
            arguments_.size() > limit ||
            args.size() > limit - arguments_.size()) {
            return {};
        }

        const std::uint32_t offset = static_cast<std::uint32_t>(arguments_.size());
        arguments_.insert(
            arguments_.end(),
            args.begin(),
            args.end()
        );

        const CallSiteId call_site_id =
            CallSiteId(static_cast<std::uint32_t>(calls_.size()));

        calls_.push_back({
            .callee = std::string(callee),
            .offset = offset,
            .count = static_cast<std::uint32_t>(args.size())
        });

        return call_site_id;
    }


    [[nodiscard]] const CallSite* call_site(
        CallSiteId id
    ) const noexcept {
        if (id.index >= calls_.size()) {
            return {};
        }

        return &calls_.at(id.index);
    }

    [[nodiscard]] std::span<const Operand> arguments(
        CallSiteId id
    ) const noexcept {
        const auto* call = call_site(id);
        if (!call) {
            return {};
        }

        return std::span<const Operand>{arguments_}.subspan(
            call->offset, call->count
        );
    }

    /// 返回整个函数的只读指令视图；下标即 InstId。
    /// @warning 后续 append、对象移动或析构会使返回的 span 失效。
    [[nodiscard]] std::span<const IRInst>
        instructions() const noexcept {
        return insts_;
    }

    /// 返回本对象持有的链接名视图；名字由 func_name 拥有。
    /// @warning 对象移动、set_signature 或析构后不要继续使用该视图。
    std::string_view name() const noexcept {
        return func_name;
    }
    /// 返回签名中的返回类型编号；未调用 set_signature 时为无效 TypeId。
    TypeId return_type() const noexcept {
        return return_type_;
    }
    /// 返回形参类型序列，顺序即 SlotId 0..param_count-1。
    /// @warning 与槽表共享存储；add_local/set_signature 或对象移动后失效。
    std::span<const TypeId> param_types() const noexcept {
        return std::span<const TypeId>{slot_types_}
            .first(param_count_);
    }
    /**
     * @brief 追加一个局部变量槽并返回其 SlotId。
     *
     * @param type 槽的 C 类型编号；必须不是无效 TypeId。本函数不要求它是整数，
     *             非整数槽会在 lower_integer_type 或 verify 的槽访问检查中失败。
     * @return 新槽编号；type 无效或槽编号耗尽时返回 Invalid，槽表不变。
     * @post 成功时 slot_count() 加一，已有 SlotId 不变；参数槽仍在前
     *       param_count_ 个位置。调用方之后取得的类型 span/引用可能已失效。
     * @par Complexity
     * 均摊 O(1)。
     */
    [[nodiscard]]
    SlotId add_local(TypeId type) {
        if (!type.valid() || slot_types_.size() >= SlotId::invalid) {
            return {};
        }

        const SlotId id{
            static_cast<std::uint32_t>(slot_types_.size())
        };

        slot_types_.push_back(type);
        return id;
    }

    /// 返回槽总数（形参槽加局部变量槽）。
    [[nodiscard]]
    std::size_t slot_count() const noexcept {
        return slot_types_.size();
    }

    /**
     * @brief 按 SlotId 取得槽的 C 类型。
     * @return 编号在 [0, slot_count()) 内时返回保存的 TypeId；越界（含无效
     *         编号）返回无效 TypeId。
     * @note 前 param_types().size() 个槽对应形参，其后由 add_local 追加。
     */
    [[nodiscard]]
    TypeId slot_type(SlotId id) const noexcept {
        if (id.index >= slot_types_.size()) {
            return {};
        }
        return slot_types_[id.index];
    }

    [[nodiscard]] bool vaild_inst(InstId inst) {
        return inst.index < insts_.size();
    }

    /**
     * @brief 分配一个新的标签编号，不生成 Label 指令。
     * @return 下一个未使用的 LabelId；标签编号耗尽时返回 Invalid，计数不推进。
     * @post 成功时 label_count() 加一；调用方随后用 label_of 构造操作数，并在
     *       定义点 append(IROpcode::Label, ...)。是否定义、引用和重复定义由
     *       verify 检查；未被引用的标签可以不定义。
     * @par Complexity
     * O(1)。
     */
    [[nodiscard]] LabelId new_label() noexcept {
        if (label_count_ == LabelId::invalid) {
            return {};
        }

        return LabelId(label_count_++);
    }

    /// 返回已分配的标签数，也是下一次 new_label 将使用的编号。
    [[nodiscard]] std::uint32_t label_count() const noexcept {
        return label_count_;
    }

    /// 返回常量池条目数；常量值本身需经 unpack_operand 读取。
    size_t consts_size() const noexcept{
        return consts_.size();
    }
    /**
     * @brief 设置函数链接名、返回类型和形参类型，并把槽表重置为形参表。
     *
     * @param name 链接名（C++ 已修饰）；复制保存，调用后不再依赖输入 view。
     * @param return_type 返回类型编号；本函数不检查其有效性或是否为整数类型。
     * @param params 形参类型序列，顺序即 SlotId 0..params.size()-1；复制到槽表。
     * @pre 应在 add_local 和 append 之前调用。函数会清空并重建槽表，使之前
     *      添加的局部槽及旧 SlotId 失效；不会清空指令、常量池或标签计数。
     * @post name()/return_type()/param_types() 返回新值，slot_count() ==
     *       params.size()；已有指令和常量池不变。
     * @warning 不检查 params.size() 是否超出编号容量，也不验证 TypeId；这些由
     *          调用方保证。
     */
    void set_signature(
        std::string_view name,
        TypeId return_type,
        std::span<const TypeId> params
    ) {
        func_name = name;
        return_type_ = return_type;
        param_count_ = static_cast<std::uint32_t>(params.size());
        slot_types_.assign(params.begin(), params.end());
    }

private:
    /// 追加一个常量池条目；池满时返回 Invalid 且不写入。调用方负责回滚。
    [[nodiscard]] ConstId add_constant(IntegerValue value) {
        // UINT32_MAX 是无效编号。即使关闭断言，也必须在窄化和写入前检查。
        if (consts_.size() >= ConstId::invalid) {
            return {};
        }
        const ConstId id{static_cast<std::uint32_t>(consts_.size())};
        consts_.push_back(value);
        return id;
    }

    std::pmr::vector<IRInst> insts_; ///< 指令表；下标即 InstId。
    std::pmr::vector<IntegerValue> consts_; ///< 大整数常量池；下标即 ConstId，值为原始位模式。
    std::pmr::vector<TypeId> slot_types_; ///< 槽类型表；前 param_count_ 个是形参，其后是局部变量。
    std::pmr::vector<CallSite> calls_;
    std::pmr::vector<Operand> arguments_;
    std::uint32_t param_count_{}; ///< 形参个数；param_types() 用它截取槽表前缀。
    std::uint32_t label_count_{}; ///< 已分配标签数；也是下一个 new_label 的编号。
    std::string func_name; ///< 拥有的链接名；name() 返回其视图。
    TypeId return_type_; ///< 返回类型编号；默认无效，由 set_signature 设置。
};
