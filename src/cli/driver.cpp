#include "driver.hpp"

#include "actions.hpp"
#include "source_file.hpp"

#include <fstream>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

namespace cli {
namespace {
enum class Mode { Tokens, Preprocess, Assembly };

struct Options {
    Mode mode = Mode::Tokens;
    const char* input = nullptr;
};

std::optional<Options> parse_options(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "-E" || arg == "-S") {
            if (options.mode != Mode::Tokens) return std::nullopt;
            options.mode = arg == "-E" ? Mode::Preprocess : Mode::Assembly;
        } else {
            if (arg.empty() || arg.starts_with('-') || options.input) return std::nullopt;
            options.input = argv[i];
        }
    }
    if (!options.input) return std::nullopt;
    return options;
}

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
    const auto options = parse_options(argc, argv);
    if (!options) {
        diagnostics << "usage: ttc [-E | -S] <source-file>\n";
        return 1;
    }

    FileTable files;
    const auto* source = read_input(files, options->input, diagnostics);
    if (!source) return 1;

    bool ok = false;
    switch (options->mode) {
    case Mode::Tokens:
        ok = dump_tokens(*source, output, diagnostics);
        break;
    case Mode::Preprocess:
        ok = write_preprocessed_source(files, source->path(), output, diagnostics);
        break;
    case Mode::Assembly:
        ok = write_assembly(files, source->path(), output, diagnostics);
        break;
    }
    if (!output.flush()) {
        diagnostics << source->path() << ": error: cannot write output\n";
        return 1;
    }
    return ok ? 0 : 1;
}
} // namespace cli
