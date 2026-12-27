#pragma once

#include "token.hpp"
#include "lib/language.hpp"

#include <cstddef>
#include <optional>
#include <string_view>

class Lexer {
public:
    explicit constexpr Lexer(
        std::string_view source,
        Language language = Language::C
    ) :
        source_(source), language_(language){}
    Token next_token() noexcept;
    Token peek_next_token() noexcept;
private:
    std::string_view source_;
    std::size_t pos_{};
    std::optional<Token> lookahead_;
    Language language_;

    char advance() noexcept { return source_[pos_++]; }
    [[nodiscard]] bool is_at_end() const noexcept { return pos_ >= source_.size(); }
    [[nodiscard]] char peek() const noexcept { return is_at_end() ? '\0' : source_[pos_]; }
    [[nodiscard]] char peek_next() const noexcept {
        return (pos_ + 1 >= source_.size()) ? '\0' : source_[pos_ + 1];
    }

    [[nodiscard]] std::optional<Token> skip_whitespace_and_comments() noexcept;
    Token scan_token() noexcept;
    Token scan_identifier_or_keyword() noexcept;
    Token scan_number() noexcept;
    Token scan_string() noexcept;
};
