#pragma once

#include "lexer/lexer.hpp"
#include "macro/detail/macro_def.hpp"
#include "pp_token.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

class Arena;
class FileTable;
class SourceFile;

struct ExpansionFrame {
    std::span<const PPToken> body{};
    std::size_t index{0};
    PPToken site{};
    const HideNode* hide{nullptr};
};

enum class ExpansionResult : std::uint8_t {
    Unchanged,
    Expanded,
    Empty,
    Invalid,
};

class Preprocessor {
public:

    Preprocessor(Arena& arena, FileTable& files, Language language);
    bool open_main_file(std::string_view path);
    [[nodiscard]] PPToken next_token();

private:
    Arena& arena_;
    FileTable& files_;
    const SourceFile* current_file_{};
    std::optional<Lexer> lexer_;
    std::uint32_t last_source_line_{};
    std::vector<ExpansionFrame> expansions_;
    std::unordered_map<std::string_view, MacroDef> macros_;
    Language language_;


    bool push_file(std::string_view path);
    PPToken to_pp_token(const Token& raw) const noexcept;
    PPToken peek_next_pp_token() noexcept;
    PPToken read_source_token() noexcept;
    void pop_exhausted_frames(std::size_t floor) noexcept;
    PPToken peek_raw_token(std::size_t floor, bool allow_lexer) noexcept;
    PPToken read_raw_token(
        std::size_t floor,
        bool allow_lexer,
        bool& from_lexer,
        bool& at_line_start
    ) noexcept;
    bool handle_directive(const PPToken& hash);
    bool make_macro(const PPToken& name);
    bool collect_arguments(
        const MacroDef& macro,
        std::size_t floor,
        bool allow_lexer,
        std::vector<std::vector<PPToken>>& args,
        PPToken& rparen
    );
    bool expand_argument(
        std::span<const PPToken> arg_tokens,
        std::vector<PPToken>& out
    );
    ExpansionResult try_expand_macro(
        PPToken& token,
        std::size_t floor,
        bool allow_lexer
    );
    PPToken next_expanded_token(std::size_t floor, bool allow_lexer);
    PPToken synthesize_builtin(BuiltinMacro kind, PPToken token) const;
};
