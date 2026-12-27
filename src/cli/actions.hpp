#pragma once

#include "lib/language.hpp"

#include <cstdint>
#include <iosfwd>
#include <string_view>

class FileTable;
class SourceFile;

namespace cli {
enum class Stage : std::uint8_t;
bool dump_tokens(
    const SourceFile& source,
    std::ostream& output, std::ostream& diagnostics,
    Language language = Language::C);
bool write_preprocessed_source(
    FileTable& files, std::string_view path,
    std::ostream& output, std::ostream& diagnostics,
    Language language = Language::C);
bool write_ir_or_assembly(
    Stage stop_after,
    FileTable& files, std::string_view path,
    std::ostream& output, std::ostream& diagnostics,
    Language language = Language::C);
} // namespace cli
