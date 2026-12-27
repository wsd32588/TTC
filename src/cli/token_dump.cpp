#include "actions.hpp"

#include "lexer/lexer.hpp"
#include "lib/source_file.hpp"

#include <iomanip>
#include <ostream>

namespace cli {
bool dump_tokens(const SourceFile& source, std::ostream& output, std::ostream& diagnostics, Language language) {
    const auto text = source.text();
    Lexer lexer(text, language);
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
} // namespace cli
