#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

enum class TokenKind : std::uint8_t {
#define TOK(name) name,
#define KEYWORD(name, str) name,
#define CXX_KEYWORD KEYWORD
#define SIGNAL(name, str) name,
#include "def/tokens_kind.def"
#undef TOK
#undef CXX_KEYWORD
#undef KEYWORD
#undef SIGNAL


};

struct Token {
    TokenKind kind;
    std::size_t offset;
    std::size_t length;
};

constexpr std::string_view enum_name(TokenKind kind) noexcept {
    switch (kind) {
#define TOK(name) case TokenKind::name: return #name;
#define KEYWORD(name, str) case TokenKind::name: return #name;
#define CXX_KEYWORD KEYWORD
#define SIGNAL(name, str) case TokenKind::name: return #name;
#include "def/tokens_kind.def"
#undef TOK
#undef CXX_KEYWORD
#undef KEYWORD
#undef SIGNAL
    }
    return "Unknown";
}

constexpr std::string_view token_kind_name(TokenKind kind) noexcept {
    return enum_name(kind);
}

constexpr std::string_view token_spelling(TokenKind kind) noexcept {
    switch (kind) {
#define TOK(name)          case TokenKind::name: return {};
#define KEYWORD(name, str) case TokenKind::name: return str;
#define CXX_KEYWORD KEYWORD
#define SIGNAL(name, str)  case TokenKind::name: return str;
#include "def/tokens_kind.def"
#undef TOK
#undef CXX_KEYWORD
#undef KEYWORD
#undef SIGNAL
    }
    return {};
}
