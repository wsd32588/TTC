#include "lexer/lexer.hpp"
#include "token_tables.hpp"

#include <algorithm>

namespace {
constexpr bool is_alpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

constexpr bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

constexpr bool is_alnum(char c) noexcept {
    return is_alpha(c) || is_digit(c);
}
}

std::optional<Token> Lexer::skip_whitespace_and_comments() noexcept {
    while (!is_at_end()) {
        const char c = peek();
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\v' || c == '\f') {
            advance();
        } else if (c == '/' && peek_next() == '/') {
            while (!is_at_end() && peek() != '\n' && peek() != '\r') {
                advance();
            }
        } else if (c == '/' && peek_next() == '*') {
            // 从开头的 /* 之后找结束符，避免把 /*/ 误认作完整注释。
            const auto end = source_.find("*/", pos_ + 2);
            if (end == std::string_view::npos) {
                const auto start = pos_;
                pos_ = source_.size();
                return Token{TokenKind::Invalid, start, pos_ - start};
            }
            pos_ = end + 2;
        } else {
            break;
        }
    }
    return std::nullopt;
}

Token Lexer::scan_identifier_or_keyword() noexcept {
    std::size_t start = pos_;
    while (!is_at_end() && is_alnum(peek())) {
        advance();
    }
    std::size_t len = pos_ - start;
    std::string_view text = source_.substr(start, len);
    return Token{lookup_keyword(text, language_), start, len};
}

Token Lexer::scan_number() noexcept {
    std::size_t start = pos_;
    bool is_float = false;

    while (!is_at_end() && is_digit(peek())) {
        advance();
    }
    // 识别小数点
    if (peek() == '.' && is_digit(peek_next())) {
        is_float = true;
        advance(); // 吃掉 '.'
        while (!is_at_end() && is_digit(peek())) {
            advance();
        }
    }

    if (!is_float) {
        while (!is_at_end() && is_alnum(peek())) {
            advance();
        }
    }

    std::size_t len = pos_ - start;
    TokenKind kind = is_float ? TokenKind::Float : TokenKind::Integer;
    return Token{kind, start, len};
}

Token Lexer::scan_string() noexcept {
    std::size_t start = pos_;
    advance(); // 吃掉开头的 '"'

    while (!is_at_end() && peek() != '"') {
        if (peek() == '\\' && !is_at_end()) {
            advance(); // 跳过转义反斜杠 '\'
        }
        if (!is_at_end()) {
            advance();
        }
    }

    if (is_at_end()) {
        // 未闭合的字符串字面量
        std::size_t len = pos_ - start;
        return Token{TokenKind::Invalid, start, len};
    }

    advance(); // 吃掉结尾的 '"'
    std::size_t len = pos_ - start;
    return Token{TokenKind::String, start, len};
}

Token Lexer::peek_next_token() noexcept {
    if (!lookahead_) {
        lookahead_.emplace(scan_token());
    }
    return *lookahead_;
}

Token Lexer::next_token() noexcept {
    if (lookahead_) {
        const Token token = *lookahead_;
        lookahead_.reset();
        return token;
    }
    return scan_token();
}

Token Lexer::scan_token() noexcept {
    if (auto error = skip_whitespace_and_comments()) return *error;
    Token res{
        TokenKind::Invalid,
        pos_,
        0
    };
    if (is_at_end()) {
        res.kind = TokenKind::End;
        return res;
    }

    std::size_t start = pos_;
    char c = peek();

    if (is_alpha(c)) {
        return scan_identifier_or_keyword();
    }

    if (is_digit(c)) {
        return scan_number();
    }

    if (c == '"') {
        return scan_string();
    }

    if (source_.size() - start >= 2) {
        const std::size_t limit = std::min(max_signal_length, source_.size() - start);

        for (std::size_t length = limit; length > 0; --length) {
            const auto kind = lookup_signal(source_.substr(start, length));
            if (kind == TokenKind::Invalid) {
                continue;
            }

            for (std::size_t i = 0; i < length; ++i) {
                advance();
            }
            return Token{kind, start, length};
        }

        advance();
        return Token{TokenKind::Invalid, start, 1};
    }

    advance();
    size_t len = pos_ - start;
    std::string_view text = source_.substr(start, len);
    res.kind = lookup_signal(text);
    res.length = len;
    res.offset = start;
    return res;
}
