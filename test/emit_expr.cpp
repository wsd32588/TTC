#include "codegen/x86_64.hpp"
#include "parser/parser.hpp"
#include "units/translation.hpp"

#include <iostream>

// 给 cli.sh 生成未折叠的单函数汇编，实际执行算术指令。
int main(int argc, char** argv) {
    if (argc != 2) return 1;
    FileTable files;
    files.add("expr.c", argv[1]);
    TranslationUnit unit;
    {
        Parser parser(files, unit);
        if (!parser.open_main_file("expr.c") || !parser.function_definition() ||
            parser.current_token().kind != TokenKind::End) {
            std::cerr << "Failed to parse " << argv[1] << '\n';
            return 1;
        }
    }
    codegen::x86_64 backend(unit, std::cout, codegen::ConstantFolding::Disabled);
    const auto result = backend.generate();
    if (!result) std::cerr << result.error().message() << '\n';
    return result ? 0 : 1;
}
