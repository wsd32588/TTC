#pragma once

#include <iosfwd>
#include <string_view>

class FileTable;
class SourceFile;

namespace cli {
bool dump_tokens(const SourceFile& source, std::ostream& output, std::ostream& diagnostics);
bool write_preprocessed_source(FileTable& files, std::string_view path,
                               std::ostream& output, std::ostream& diagnostics);
bool write_assembly(FileTable& files, std::string_view path,
                    std::ostream& output, std::ostream& diagnostics);
} // namespace cli
