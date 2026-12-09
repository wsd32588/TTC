#include "preprocessor/preprocessor.hpp"
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

Preprocessor::Preprocessor(Arena& arena, FileTable& files)
    : arena_(arena), files_(files) {
#define BUILTIN_MACRO(id, spelling) \
    macros_.emplace(spelling, MacroDef{.name = spelling, .builtin = BuiltinMacro::id});
#include "def/builtin_macros.def"
#undef BUILTIN_MACRO
    }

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
    lexer_.emplace(file->text());
    last_source_line_ = 0;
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

// 制作宏
bool Preprocessor::make_macro(const PPToken& name) {
    std::vector<PPToken> values;
    std::vector<std::string_view> params;
    bool is_function_like = false;

    int deepth = 0;
    const PPToken first = peek_next_pp_token();
    if (first.text == "(" && (name.text.size() + name.offset) == first.offset) {
        is_function_like = true;
        deepth++;
        while (deepth != 0) {
            lexer_->next_token();
            PPToken param = peek_next_pp_token();
            if (param.kind == TokenKind::End || param.line != name.line) {
                return false;
            }
            if (param.kind == TokenKind::RParen) {
                lexer_->next_token();  // 消费 ')'
                deepth--;
                break;                 // 跳过下面的 push_back
            }

            if (param.kind == TokenKind::Comma) {
                continue;
            }
            params.push_back(param.text);
        }
    }
    while (true) {
        const PPToken next = peek_next_pp_token();
        if (next.kind == TokenKind::End || next.line != name.line) {
            break;
        }

        values.push_back(next);
        lexer_->next_token();  // 消费刚刚预读的 Token
    }
    const auto body = arena_.copy_span(
        std::span<const PPToken>{values.data(), values.size()});

    const auto frozen_params = arena_.copy_span(
        std::span<const std::string_view>{params.data(), params.size()});

    return macros_.emplace(name.text, MacroDef{
        .name = name.text,
        .is_function_like = is_function_like,
        .params = frozen_params,
        .body = body,
    }).second;
}

// 输出当前位置的token
PPToken Preprocessor::to_pp_token(Token raw) const noexcept {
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
    if (file) {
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
    lexer_.emplace(source->text());

    return true;
}

namespace {
bool is_hidden(const HideNode* head, std::string_view name) noexcept {
    for (const auto* node = head; node != nullptr; node = node->next) {
        if (node->macro_name == name) {
            return true;
        }
    }
    return false;
}
}

bool Preprocessor::try_expand_macro(PPToken& token) {
    if (token.kind != TokenKind::Identifier || is_hidden(token.hide_set, token.text)) {
        return false;
    }

    const auto found = macros_.find(token.text);
    if (found == macros_.end()) {
        return false;
    }

    const MacroDef& macro = found->second;
    if (macro.builtin == BuiltinMacro::Line) {
        token = synthesize_builtin(macro.builtin, token);
        return true;
    }
    if (macro.builtin != BuiltinMacro::None || macro.body.empty()) {
        return false;
    }

    std::span<const PPToken> body = macro.body;

    if (macro.is_function_like) {
        if (peek_next_pp_token().kind != TokenKind::LParen) {
            return false;
        }
        lexer_->next_token();  // 消费外层 '('
        int depth = 1;
        std::vector<std::vector<PPToken>> args(1);  // 先建一组空实参

        while (depth != 0) {
            const PPToken next = read_source_token();
            if (next.kind == TokenKind::End || next.kind == TokenKind::Invalid) {
                token.kind = TokenKind::Invalid;
                return true;
            }

            if (next.kind == TokenKind::LParen) {
                ++depth;
            } else if (next.kind == TokenKind::RParen) {
                --depth;
            }

            if (depth == 0) {
                break;
            }
            if (next.kind == TokenKind::Comma && depth == 1) {
                args.emplace_back();
                continue;
            }

            args.back().push_back(next);
        }
    
        std::vector<PPToken> replaced;

        if (args.size() != macro.params.size()) {
            token.kind = TokenKind::Invalid;
            return false;
        }

        for (const PPToken& part : macro.body) {
            std::size_t param_index = 0;
            while (param_index < macro.params.size() &&
                macro.params[param_index] != part.text) {
                ++param_index;
            }

            if (part.kind == TokenKind::Identifier &&
                param_index < macro.params.size()) {
                for (const PPToken& arg_token : args[param_index]) {
                    replaced.push_back(arg_token);
                }
            } else {
                replaced.push_back(part);
            }
        }

        body = arena_.copy_span(
            std::span<const PPToken>{replaced.data(), replaced.size()});
    }

    active_body_ = body;
    active_index_ = 1;
    expansion_site_ = token;

    token.kind = body.front().kind;
    token.text = body.front().text;
    return true;
}

PPToken Preprocessor::synthesize_builtin(BuiltinMacro kind, PPToken token) {
    if (kind == BuiltinMacro::Line) {
        token.kind = TokenKind::Integer;
        token.text = arena_.copy_string(std::to_string(token.line));
    }
    return token;
}
