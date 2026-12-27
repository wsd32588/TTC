#pragma once

#include "lexer/token.hpp"
#include "lib/language.hpp"
#include <string_view>

struct TokenEntry {
    std::string_view text;
    TokenKind kind;
};

inline constexpr TokenEntry keywords[] = {
#define TOK(name)
#define KEYWORD(name, str) {str, TokenKind::name},
#define CXX_KEYWORD(name, str)
#define SIGNAL(name, str)
#include "def/tokens_kind.def"
#undef TOK
#undef KEYWORD
#undef CXX_KEYWORD
#undef SIGNAL
};

inline constexpr TokenEntry cxx_keywords[] = {
#define TOK(name)
#define KEYWORD(name, str)
#define CXX_KEYWORD(name, str) {str, TokenKind::name},
#define SIGNAL(name, str)
#include "def/tokens_kind.def"
#undef TOK
#undef KEYWORD
#undef CXX_KEYWORD
#undef SIGNAL
};

inline constexpr TokenEntry signals[] = {
#define TOK(name)
#define KEYWORD(name, str)
#define CXX_KEYWORD(name, str)
#define SIGNAL(name, str) {str, TokenKind::name},
#include "def/tokens_kind.def"
#undef TOK
#undef CXX_KEYWORD
#undef KEYWORD
#undef SIGNAL
};

inline constexpr std::size_t max_signal_length = [] {
    std::size_t longest = 0;
    for (const auto& entry : signals) {
        if (entry.text.size() > longest) {
            longest = entry.text.size();
        }
    }
    return longest;
}();

constexpr TokenKind lookup_keyword(
    std::string_view word,
    Language language
) noexcept {
    for (const auto& entry : keywords) {
        if (entry.text == word) {
            return entry.kind;
        }
    }

    if (language == Language::CXX) {
        for (const auto& entry : cxx_keywords) {
            if (entry.text == word) {
                return entry.kind;
            }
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
