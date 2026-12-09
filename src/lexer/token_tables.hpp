#pragma once

#include "lexer/token.hpp"

#include <string_view>

struct TokenEntry {
    std::string_view text;
    TokenKind kind;
};

inline constexpr TokenEntry keywords[] = {
#define TOK(name)
#define KEYWORD(name, str) {str, TokenKind::name},
#define SIGNAL(name, str)
#include "def/tokens_kind.def"
#undef TOK
#undef KEYWORD
#undef SIGNAL
};

inline constexpr TokenEntry signals[] = {
#define TOK(name)
#define KEYWORD(name, str)
#define SIGNAL(name, str) {str, TokenKind::name},
#include "def/tokens_kind.def"
#undef TOK
#undef KEYWORD
#undef SIGNAL
};

constexpr TokenKind lookup_keyword(std::string_view word) noexcept {
    for (const auto& entry : keywords) {
        if (entry.text == word) {
            return entry.kind;
        }
    }
    return TokenKind::Identifier; // 不在表里，就是普通变量/函数名
}

constexpr TokenKind lookup_signal(std::string_view signal) noexcept {
    for (const auto& entry : signals) {
        if (entry.text == signal) {
            return entry.kind;
        }
    }
    return TokenKind::Invalid;
}
