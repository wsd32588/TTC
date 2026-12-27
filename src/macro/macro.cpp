#include "preprocessor/preprocessor.hpp"

#include "lib/arena.hpp"

#include <span>
#include <string>
#include <vector>

// 单向共享链表，记录当前 Token 已经由哪些宏展开过（防 #define A A 死循环）
struct HideNode {
    std::string_view macro_name;
    const HideNode* next{nullptr};
};

Preprocessor::Preprocessor(Arena& arena, FileTable& files, Language language)
    : arena_(arena), files_(files), language_(language) {
#define BUILTIN_MACRO(id, spelling) \
    macros_.emplace(spelling, MacroDef{.name = spelling, .builtin = BuiltinMacro::id});
#include "def/builtin_macros.def"
#undef BUILTIN_MACRO
    }

// 制作宏
bool Preprocessor::make_macro(const PPToken& name) {
    std::vector<PPToken> values;
    std::vector<std::string_view> params;
    bool is_function_like = false;

    const PPToken first = peek_next_pp_token();
    if (first.text == "(" && (name.text.size() + name.offset) == first.offset) {
        int depth = 1;
        is_function_like = true;
        while (depth != 0) {
            lexer_->next_token();
            PPToken param = peek_next_pp_token();
            if (param.kind == TokenKind::End || param.line != name.line) {
                return false;
            }
            if (param.kind == TokenKind::RParen) {
                lexer_->next_token();  // 消费 ')'
                depth--;
                if (depth == 0) {
                    break;                 // 跳过下面的 push_back
                }
            }

            if (param.kind == TokenKind::Comma) {
                
                continue;
            }
            params.push_back(param.text);
        }
    }
    while (true) {
        const PPToken next = peek_next_pp_token();
        // 无效 Token 留给外层报告，不能藏在未被调用的宏里。
        if (next.kind == TokenKind::End || next.kind == TokenKind::Invalid ||
            next.line != name.line) {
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

PPToken Preprocessor::synthesize_builtin(
    const BuiltinMacro kind, PPToken token
)const{
    if (kind == BuiltinMacro::Line) {
        token.kind = TokenKind::Integer;
        token.text = arena_.copy_string(std::to_string(token.line));
    }
    return token;
}
