#include "driver.hpp"
#include "options.hpp"
#include "actions.hpp"
#include "lib/source_file.hpp"

#include <fstream>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

namespace cli {
namespace {
const SourceFile* read_input(FileTable& files, const char* path, std::ostream& diagnostics) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        diagnostics << path << ": error: cannot open input file\n";
        return nullptr;
    }

    std::string text;
    char buffer[4096];
    while (input) {
        input.read(buffer, sizeof buffer);
        text.append(buffer, static_cast<std::size_t>(input.gcount()));
    }
    if (input.bad() || !input.eof()) {
        diagnostics << path << ": error: cannot read input file\n";
        return nullptr;
    }

    const auto fid = files.add(path, std::move(text));
    return files.file(fid);
}
} // namespace

int run(int argc, char** argv, std::ostream& output, std::ostream& diagnostics) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        print_help(output);
        return output.flush() ? 0 : 1;
    }

    const auto parsed = parse_options(argc, argv, diagnostics);
    if (!parsed) {
        if (parsed.error() == std::errc::not_supported) {
            diagnostics << "ttc: error: " << parsed.error().message() << '\n';
        } else {
            print_usage(diagnostics);
        }
        return 1;
    }
    const auto& options = parsed.value();

    FileTable files;
    const auto* source = read_input(files, options.input, diagnostics);
    if (!source) return 1;

    bool ok = false;
    const Language language = options.language.value_or(
        detect_language(source->path())
    );
    switch (options.stop_after) {
    case Stage::Lexer:
        ok = dump_tokens(*source, output, diagnostics, language);
        break;
    case Stage::Preprocessor:
        ok = write_preprocessed_source(files, source->path(), output, diagnostics, language);
        break;
    case Stage::IR:
    case Stage::Assembly:
        ok = write_ir_or_assembly(options.stop_after, files, source->path(),
                                  output, diagnostics, language);
        break;
    default:
        diagnostics << "ttc: error: no handler for selected stage\n";
        return 1;
    }
    if (!output.flush()) {
        diagnostics << source->path() << ": error: cannot write output\n";
        return 1;
    }
    return ok ? 0 : 1;
}
} // namespace cli
