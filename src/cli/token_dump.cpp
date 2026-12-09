#include "token_dump.hpp"

#include "lexer/lexer.hpp"
#include "preprocessor/preprocessor.hpp"
#include "source_file.hpp"

#include <cstdint>
#include <iomanip>
#include <ostream>
#include <string>

bool dump_tokens(const SourceFile& source, std::ostream& output, std::ostream& diagnostics) {
    const auto text = source.text();
    Lexer lexer(text);
    bool had_error = false;

    for (;;) {
        const Token token = lexer.next_token();
        const auto [line, column] = source.position_at(token.offset);
        const auto spelling = text.substr(token.offset, token.length);

        const bool invalid = token.kind == TokenKind::Invalid;
        std::ostream& stream = invalid ? diagnostics : output;
        stream << source.path() << ':' << line << ':' << column << ": ";
        if (invalid) {
            stream << "error: invalid token ";
            had_error = true;
        } else {
            stream << token_kind_name(token.kind) << ' ';
        }
        stream << std::quoted(spelling) << '\n';

        if (token.kind == TokenKind::End) {
            return !had_error;
        }
    }
}

bool write_preprocessed_source(Preprocessor& preprocessor, std::string_view path,
                               std::ostream& output, std::ostream& diagnostics) {
    std::string text;
    std::uint32_t previous_line = 0;

    for (;;) {
        const PPToken token = preprocessor.next_token();
        if (token.kind == TokenKind::End) {
            break;
        }
        if (token.kind == TokenKind::Invalid) {
            diagnostics << path << ':' << token.line << ": error: invalid token "
                        << std::quoted(token.text) << '\n';
            return false;
        }

        if (!text.empty()) {
            text.push_back(token.line == previous_line ? ' ' : '\n');
        }
        text.append(token.text);
        previous_line = token.line;
    }

    if (!text.empty()) {
        text.push_back('\n');
    }
    output << text;
    output.flush();
    if (!output) {
        diagnostics << path << ": error: cannot write preprocessed output\n";
        return false;
    }
    return true;
}
