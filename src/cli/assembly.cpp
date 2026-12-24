#include "actions.hpp"

#include "codegen/x86_64.hpp"
#include "diagnostic.hpp"
#include "parser/parser.hpp"
#include "units/translation.hpp"
#include "ir/ir_builder.hpp"

#include <iomanip>
#include <ostream>
#include <sstream>

namespace cli {
namespace {
// C 源码位置由调用方输出，TTC 自身的位置单独放在下一行。
void finish_diagnostic(std::ostream& out, [[maybe_unused]] const CodeError& error) {
#ifndef NDEBUG
    error.write_origin(out);
#endif
    out << '\n';
}

bool parse_translation_unit(
    FileTable& files, std::string_view path, TranslationUnit& unit, std::ostream& diagnostics
) {
    Parser parser(files, unit);
    if (!parser.open_main_file(path)) {
        diagnostics << path << ": error: cannot open source for parsing\n";
        return false;
    }

    while (parser.current_token().kind != TokenKind::End) {
        const auto fn = parser.function_definition();
        if (!fn) {
            const auto& token = parser.current_token();
            diagnostics << path << ':' << token.line << ": error: ";
            if (token.kind == TokenKind::Invalid) {
                diagnostics << "invalid token " << std::quoted(token.text);
            } else {
                diagnostics << fn.error().message();
            }
            finish_diagnostic(diagnostics, fn.error());
            return false;
        }
    }
    return true;
}
} // namespace

bool write_assembly(
    FileTable& files, std::string_view path,
    std::ostream& output, std::ostream& diagnostics
) {
    TranslationUnit unit;
    if (!parse_translation_unit(files, path, unit, diagnostics)) return false;

    // Parser 已销毁。节点由 unit 持有，函数名等 string_view 仍借用 files 中的源码。
    // 后面的函数可能求值失败，全部生成成功后再写入标准输出。
    std::ostringstream assembly;
    codegen::x86_64 backend(unit, assembly);
    IRBuilder builder(unit, eval::EvalMode::Required);
    const auto module = builder.lower_module();

    if (!module) {
        diagnostics << path << ": error: " << module.error().message();
        finish_diagnostic(diagnostics, module.error());
        return false;
    }

    const auto result = backend.generate(module.value());
    if (!result) {
        diagnostics << path << ": error: " << result.error().message();
        finish_diagnostic(diagnostics, result.error());
        return false;
    }
    output << assembly.view();
    return true;
}
} // namespace cli
