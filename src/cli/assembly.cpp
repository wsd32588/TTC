#include "actions.hpp"

#include "codegen/x86_64.hpp"
#include "parser/parser.hpp"

#include <iomanip>
#include <ostream>
#include <sstream>

namespace cli {
bool write_assembly(FileTable& files, std::string_view path,
                    std::ostream& output, std::ostream& diagnostics) {
    Parser parser(files);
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
            diagnostics << '\n';
            return false;
        }
    }

    // 后面的函数可能求值失败，全部生成成功后再写入标准输出。
    std::ostringstream assembly;
    codegen::x86_64 backend(parser.functions(), parser.statement(), parser.expressions(), assembly);
    const auto result = backend.generate();
    if (!result) {
        diagnostics << path << ": error: " << result.error().message() << '\n';
        return false;
    }
    output << assembly.view();
    return true;
}
} // namespace cli
