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

class x86_64 {
public:
    x86_64(std::ostream& out) : out_(out) {}

    CodeResult<void> generate(const IRModule& module);

private:
    CodeResult<void> emit_function(const IRFunction& fn);
    CodeResult<void> load_operand(
        const Operand& operand,
        Reg dst,
        const StackFrame& frame
    );

    void store_result(
        InstId id,
        Reg src,
        const StackFrame& frame
    );

    CodeResult<void> emit_inst(
        const IRFunction& fn,
        InstId id,
        const StackFrame& frame
    );
    void emit_prologue(std::size_t frame_size);
    void emit_epilogue();
    void emit_address(Reg base, std::int32_t disp);
    CodeResult<void> store_parameters(
        const IRFunction& fn,
        const StackFrame& frame
    );
    

    void emit(const MInst& inst);

    std::string_view current_function_;
    std::ostream& out_;
};
} // namespace codegen
