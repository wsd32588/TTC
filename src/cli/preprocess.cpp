#include "actions.hpp"

#include "lib/arena.hpp"
#include "preprocessor/preprocessor.hpp"

#include <cstdint>
#include <iomanip>
#include <ostream>
#include <string>

namespace cli {
bool write_preprocessed_source(
    FileTable& files, std::string_view path,
    std::ostream& output, std::ostream& diagnostics,
    Language language
) {
    Arena arena;
    Preprocessor preprocessor(arena, files, language);
    if (!preprocessor.open_main_file(path)) {
        diagnostics << path << ": error: cannot open source for preprocessing\n";
        return false;
    }
    
    std::string text;
    std::uint32_t previous_line = 0;
    for (;;) {
        const PPToken token = preprocessor.next_token();
        if (token.kind == TokenKind::End) break;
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

    if (!text.empty()) text.push_back('\n');
    output << text;
    return true;
}
} // namespace cli
