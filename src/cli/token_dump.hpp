#pragma once

#include <iosfwd>
#include <string_view>

class Preprocessor;
class SourceFile;

bool dump_tokens(const SourceFile& source, std::ostream& output, std::ostream& diagnostics);
bool write_preprocessed_source(Preprocessor& preprocessor, std::string_view path,
                               std::ostream& output, std::ostream& diagnostics);
