#include "lib/enum_name.hpp"
#include "ir/instruction.hpp"
#include "lexer/token.hpp"
#include "parser/parser_error.hpp"
#include "lib/unsupported.hpp"

#include <sstream>
#include <string_view>

static_assert(enum_name(TokenKind::Assign) == "Assign");
static_assert(enum_name(IROpcode::LoadSlot) == "LoadSlot");
static_assert(enum_name<ParserError::ExpectedSemicolon>() == "ExpectedSemicolon");
static_assert(enum_name<static_cast<ParserError>(120)>().empty());

namespace {
// 跟随源文件移动，检查报告的是第一次失败的行，避免把行号写死。
[[maybe_unused]] constexpr auto failure_line = __LINE__ + 2;
CodeResult<int> fail() {
    return unsupported(TokenKind::Assign);
}

CodeResult<void> propagate() {
    (void)TRY(fail());
    return CodeResult<void>::Ok();
}

CodeResult<int> outer() {
    TRY_VOID(propagate());
    return CodeResult<int>::Ok(0);
}

CodeResult<void> into() {
    int value;
    TRY_INTO(value, fail());
    (void)value;
    return CodeResult<void>::Ok();
}
} // namespace

int main() {
    const auto result = outer();
    const auto forwarded = into();
    if (result || forwarded || result.error() != std::errc::not_supported ||
        result.error() != forwarded.error() ||
        result.error().message() != "Assign ('=') is not supported") return 1;

    const auto zero = unsupported(IROpcode::InValid);
    if (!zero || zero != std::errc::not_supported ||
        unsupported(IROpcode::BrZero).message() != "BrZero is not supported") return 2;

    const auto ec = make_error_code(ParserError::ExpectedSemicolon);
    [[maybe_unused]] constexpr auto explicit_line = __LINE__ + 1;
    const auto explicit_err = CodeResult<void>::Err(ec);
    if (explicit_err || explicit_err.error() != ParserError::ExpectedSemicolon) return 3;
#ifndef NDEBUG
    const auto loc = result.error().origin;
    std::ostringstream out;
    out << result.error();
    if (!out.view().starts_with("Assign ('=') is not supported\n  TTC: ") ||
        out.view().find("diagnostic.cpp:") == std::string_view::npos) return 5;
    if (loc.line() != failure_line || forwarded.error().origin.line() != failure_line ||
        !std::string_view(loc.file_name()).ends_with("diagnostic.cpp") ||
        std::string_view(loc.function_name()).find("fail") == std::string_view::npos ||
        explicit_err.error().origin.line() != explicit_line) return 4;
#else
    static_assert(std::same_as<CodeResult<int>, Result<std::error_code, int>>);
#endif
}
