#include "preprocessor/preprocessor.hpp"

#include "lib/arena.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <vector>

// 单向共享链表，记录当前 Token 已经由哪些宏展开过（防自递归与互递归死循环）。
struct HideNode {
    std::string_view macro_name;
    const HideNode* next{nullptr};
};

namespace {
bool hide_contains(const HideNode* head, std::string_view name) noexcept {
    for (const auto* node = head; node != nullptr; node = node->next) {
        if (node->macro_name == name) {
            return true;
        }
    }
    return false;
}

const HideNode* hide_add(
    Arena& arena,
    const HideNode* head,
    std::string_view name
) {
    if (hide_contains(head, name)) {
        return head;
    }
    return arena.make<HideNode>(name, head);
}

const HideNode* hide_union(
    Arena& arena,
    const HideNode* a,
    const HideNode* b
) {
    if (a == b || b == nullptr) return a;
    if (a == nullptr) return b;
    const HideNode* result = a;
    for (const auto* node = b; node != nullptr; node = node->next) {
        result = hide_add(arena, result, node->macro_name);
    }
    return result;
}

const HideNode* hide_intersect(
    Arena& arena,
    const HideNode* a,
    const HideNode* b
) {
    if (a == nullptr || b == nullptr) return nullptr;
    if (a == b) return a;
    const HideNode* result = nullptr;
    for (const auto* node = a; node != nullptr; node = node->next) {
        if (hide_contains(b, node->macro_name)) {
            result = hide_add(arena, result, node->macro_name);
        }
    }
    return result;
}
} // namespace

Preprocessor::Preprocessor(Arena& arena, FileTable& files, Language language)
    : arena_(arena), files_(files), language_(language) {
#define BUILTIN_MACRO(id, spelling) \
    macros_.emplace(spelling, MacroDef{.name = spelling, .builtin = BuiltinMacro::id});
#include "def/builtin_macros.def"
#undef BUILTIN_MACRO
}

// 解析 #define 的形参表和替换体。
bool Preprocessor::make_macro(const PPToken& name) {
    std::vector<PPToken> values;
    std::vector<std::string_view> params;
    bool is_function_like = false;

    const PPToken first = peek_next_pp_token();
    if (first.kind == TokenKind::LParen &&
        first.line == name.line &&
        (name.offset + name.text.size()) == first.offset) {
        is_function_like = true;
        lexer_->next_token(); // 消费 '('

        const PPToken after_lparen = peek_next_pp_token();
        if (after_lparen.kind == TokenKind::End || after_lparen.line != name.line) {
            return false;
        }
        if (after_lparen.kind == TokenKind::RParen) {
            lexer_->next_token(); // 消费 ')'，零参数宏
        } else {
            for (;;) {
                const PPToken param = peek_next_pp_token();
                if (param.kind != TokenKind::Identifier || param.line != name.line) {
                    return false;
                }
                if (std::find(params.begin(), params.end(), param.text) != params.end()) {
                    return false;
                }
                params.push_back(param.text);
                lexer_->next_token(); // 消费形参名

                const PPToken sep = peek_next_pp_token();
                if (sep.kind == TokenKind::End || sep.line != name.line) {
                    return false;
                }
                if (sep.kind == TokenKind::RParen) {
                    lexer_->next_token(); // 消费 ')'
                    break;
                }
                if (sep.kind == TokenKind::Comma) {
                    lexer_->next_token(); // 消费 ','
                    continue;
                }
                return false;
            }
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
        lexer_->next_token(); // 消费替换体 Token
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

bool Preprocessor::collect_arguments(
    const MacroDef& macro,
    std::size_t floor,
    bool allow_lexer,
    std::vector<std::vector<PPToken>>& args,
    PPToken& rparen
) {
    bool from_lexer = false;
    bool at_line_start = false;
    const PPToken lparen = read_raw_token(floor, allow_lexer, from_lexer, at_line_start);
    if (lparen.kind != TokenKind::LParen) {
        return false;
    }

    args.clear();
    args.emplace_back();
    int depth = 1;

    while (depth != 0) {
        const PPToken next = read_raw_token(floor, allow_lexer, from_lexer, at_line_start);
        if (next.kind == TokenKind::End || next.kind == TokenKind::Invalid) {
            return false;
        }

        if (next.kind == TokenKind::LParen) {
            ++depth;
        } else if (next.kind == TokenKind::RParen) {
            --depth;
            if (depth == 0) {
                rparen = next;
                break;
            }
        } else if (next.kind == TokenKind::Comma && depth == 1) {
            args.emplace_back();
            continue;
        }

        args.back().push_back(next);
    }

    if (macro.params.empty()) {
        // 零参数宏 F() 只接受空括号，不接受 F(1) 或 F(,)。
        return args.size() == 1 && args[0].empty();
    }
    return args.size() == macro.params.size();
}

bool Preprocessor::expand_argument(
    std::span<const PPToken> arg_tokens,
    std::vector<PPToken>& out
) {
    if (arg_tokens.empty()) {
        return true;
    }

    // 实参预展开严格限定在当前 floor 之上的子帧内，不能读取外层帧或 Lexer。
    const std::size_t floor = expansions_.size();
    expansions_.push_back(ExpansionFrame{
        .body = arg_tokens,
        .index = 0,
        .site = arg_tokens.front(),
        .hide = nullptr,
    });

    for (;;) {
        const PPToken tok = next_expanded_token(floor, false);
        if (tok.kind == TokenKind::End) {
            break;
        }
        if (tok.kind == TokenKind::Invalid) {
            expansions_.resize(floor);
            return false;
        }
        out.push_back(tok);
    }

    expansions_.resize(floor);
    return true;
}

ExpansionResult Preprocessor::try_expand_macro(
    PPToken& token,
    std::size_t floor,
    bool allow_lexer
) {
    if (token.kind != TokenKind::Identifier || hide_contains(token.hide_set, token.text)) {
        return ExpansionResult::Unchanged;
    }

    const auto found = macros_.find(token.text);
    if (found == macros_.end()) {
        return ExpansionResult::Unchanged;
    }

    const MacroDef macro = found->second;
    if (macro.builtin == BuiltinMacro::Line) {
        token = synthesize_builtin(macro.builtin, token);
        return ExpansionResult::Unchanged;
    }
    if (macro.builtin != BuiltinMacro::None) {
        return ExpansionResult::Unchanged;
    }

    // 对象式宏展开：hide = hs(macro_token) U {macro.name}
    if (!macro.is_function_like) {
        if (macro.body.empty()) {
            return ExpansionResult::Empty;
        }
        const HideNode* hs = hide_add(arena_, token.hide_set, macro.name);
        std::vector<PPToken> replaced;
        replaced.reserve(macro.body.size());
        for (const PPToken& part : macro.body) {
            PPToken out_tok = part;
            out_tok.file_id = token.file_id;
            out_tok.line = token.line;
            out_tok.offset = token.offset;
            out_tok.hide_set = hide_union(arena_, part.hide_set, hs);
            replaced.push_back(out_tok);
        }
        const auto body = arena_.copy_span(
            std::span<const PPToken>{replaced.data(), replaced.size()});
        expansions_.push_back(ExpansionFrame{
            .body = body,
            .index = 0,
            .site = token,
            .hide = hs,
        });
        return ExpansionResult::Expanded;
    }

    // 函数式宏必须紧跟 '(' 才触发，否则原样保留标识符。
    if (peek_raw_token(floor, allow_lexer).kind != TokenKind::LParen) {
        return ExpansionResult::Unchanged;
    }

    std::vector<std::vector<PPToken>> args;
    PPToken rparen{};
    if (!collect_arguments(macro, floor, allow_lexer, args, rparen)) {
        return ExpansionResult::Invalid;
    }

    // 替换体为空时不预展开未使用实参。
    if (macro.body.empty()) {
        return ExpansionResult::Empty;
    }

    // Prosser 隐藏集规则：hide = (hs(macro_name) ∩ hs(rparen)) U {macro.name}
    const HideNode* common = hide_intersect(arena_, token.hide_set, rparen.hide_set);
    const HideNode* hs = hide_add(arena_, common, macro.name);

    std::vector<std::optional<std::vector<PPToken>>> expanded_args(args.size());
    std::vector<PPToken> replaced;
    replaced.reserve(macro.body.size());

    for (const PPToken& part : macro.body) {
        std::size_t param_index = macro.params.size();
        if (part.kind == TokenKind::Identifier) {
            for (std::size_t i = 0; i < macro.params.size(); ++i) {
                if (macro.params[i] == part.text) {
                    param_index = i;
                    break;
                }
            }
        }

        if (param_index < macro.params.size()) {
            // 仅对替换体实际引用的形参做惰性预展开，并缓存复用。
            if (!expanded_args[param_index]) {
                std::vector<PPToken> prescanned;
                if (!expand_argument(args[param_index], prescanned)) {
                    return ExpansionResult::Invalid;
                }
                expanded_args[param_index].emplace(std::move(prescanned));
            }
            for (PPToken arg_tok : *expanded_args[param_index]) {
                arg_tok.hide_set = hide_union(arena_, arg_tok.hide_set, hs);
                replaced.push_back(arg_tok);
            }
        } else {
            PPToken out_tok = part;
            out_tok.file_id = token.file_id;
            out_tok.line = token.line;
            out_tok.offset = token.offset;
            out_tok.hide_set = hide_union(arena_, part.hide_set, hs);
            replaced.push_back(out_tok);
        }
    }

    if (replaced.empty()) {
        return ExpansionResult::Empty;
    }

    const auto body = arena_.copy_span(
        std::span<const PPToken>{replaced.data(), replaced.size()});
    expansions_.push_back(ExpansionFrame{
        .body = body,
        .index = 0,
        .site = token,
        .hide = hs,
    });
    return ExpansionResult::Expanded;
}

PPToken Preprocessor::synthesize_builtin(
    const BuiltinMacro kind, PPToken token
) const {
    if (kind == BuiltinMacro::Line) {
        token.kind = TokenKind::Integer;
        token.text = arena_.copy_string(std::to_string(token.line));
    }
    return token;
}
