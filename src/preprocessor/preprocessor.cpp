#include "preprocessor/preprocessor.hpp"

#include "lib/source_file.hpp"

#include <fstream>
#include <iostream>
#include <string>
#include <utility>

bool Preprocessor::open_main_file(
    std::string_view path
) {
    if (path.empty()) {
        return false;
    }

    const SourceFile* file = files_.file(path);
    if (file == nullptr) {
        return false;
    }

    current_file_ = file;
    lexer_.emplace(file->text(), language_);
    last_source_line_ = 0;
    active_body_ = {};
    active_index_ = 0;
    expansion_site_ = {};
    std::erase_if(macros_, [](const auto& entry) {
        return entry.second.builtin == BuiltinMacro::None;
    });
    return true;
}


// 识别同一行内的 define 并获取宏名以及制作宏
bool Preprocessor::handle_directive(const PPToken& hash) {
    const PPToken directive = to_pp_token(lexer_->peek_next_token());
    if (directive.kind == TokenKind::End || directive.line != hash.line) {
        return true;
    }
    if (directive.kind != TokenKind::Identifier || directive.text != "define") {
        return false;
    }
    lexer_->next_token();

    const PPToken name = to_pp_token(lexer_->peek_next_token());
    if (name.kind != TokenKind::Identifier || name.line != hash.line) {
        return false;
    }
    lexer_->next_token();
    return make_macro(name);
}

// 输出当前位置的token
PPToken Preprocessor::to_pp_token(const Token& raw) const noexcept {
    const auto position = current_file_->position_at(raw.offset);
    return {
        .kind = raw.kind,
        .offset = raw.offset,
        .file_id = current_file_->fid(),
        .line = static_cast<std::uint32_t>(position.line),
        .text = current_file_->text().substr(raw.offset, raw.length),
    };
}

PPToken Preprocessor::peek_next_pp_token() noexcept {
    return to_pp_token(lexer_->peek_next_token());
}

PPToken Preprocessor::read_source_token() noexcept {
    return to_pp_token(lexer_->next_token());
}

PPToken Preprocessor::next_token() {
    if (!lexer_) {
        return {.kind = TokenKind::End};
    }

    if (active_index_ < active_body_.size()) {
        const PPToken& replacement = active_body_[active_index_++];
        PPToken result = expansion_site_;
        result.kind = replacement.kind;
        result.offset = replacement.offset + 1;
        result.text = replacement.text;
        return result;
    }

    for (;;) {
        PPToken token = read_source_token();
        if (token.kind == TokenKind::End) {
            return token;
        }

        const bool at_line_start = token.line != last_source_line_;
        last_source_line_ = token.line;
        if (token.kind == TokenKind::Hash) {
            if (at_line_start && handle_directive(token)) {
                continue;
            }
            token.kind = TokenKind::Invalid;
            return token;
        }

        try_expand_macro(token);
        return token;
    }
}

bool Preprocessor::push_file(
    std::string_view path
) {
    if (path.empty()) {
        return false;
    }

    std::string filename(path);
    std::ifstream file(filename, std::ios::binary);
    if (!file) {
        std::cerr << path << ": error: cannot open input file\n";
        return false;
    }

    std::string text;
    char buffer[4096];
    while (file) {
        file.read(buffer, sizeof buffer);
        text.append(buffer, static_cast<std::size_t>(file.gcount()));
    }
    if (file.bad() || !file.eof()) {
        std::cerr << path << ": error: cannot read input file\n";
        return false;
    }

    const auto fid = files_.add(std::move(filename), std::move(text));
    const auto* source = files_.file(fid);
    if (source == nullptr) {
        return false;
    }

    current_file_ = source;
    lexer_.emplace(source->text(), language_);
    last_source_line_ = 0;

    return true;
}
