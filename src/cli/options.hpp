#pragma once

#include "lib/language.hpp"
#include "lib/result.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>

namespace cli {
enum class Stage : std::uint8_t {
    Lexer, Preprocessor, Parser, IR, IRVerify, MachineIR, Assembly, Object
};

struct Options {
    Stage stop_after = Stage::Lexer;
    const char* input = nullptr;
    std::optional<Language> language;
};

CodeResult<Options> parse_options(int argc, char** argv, std::ostream& diagnostics);
void print_usage(std::ostream& out);
void print_help(std::ostream& out);
} // namespace cli
