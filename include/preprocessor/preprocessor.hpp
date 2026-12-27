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

class Arena;
class FileTable;
class SourceFile;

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
    std::size_t active_index_{};
    std::span<const PPToken> active_body_{};
    PPToken expansion_site_{};
    std::unordered_map<std::string_view, MacroDef> macros_;
    Language language_;


    bool push_file(std::string_view path);
    PPToken to_pp_token(const Token& raw) const noexcept;
    PPToken peek_next_pp_token() noexcept;
    PPToken read_source_token() noexcept;
    bool handle_directive(const PPToken& hash);
    bool make_macro(const PPToken& name);
    bool try_expand_macro(PPToken& token);
    PPToken synthesize_builtin(BuiltinMacro kind, PPToken token) const ;
};
