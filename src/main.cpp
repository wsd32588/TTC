#include "arena.hpp"
#include "cli/token_dump.hpp"
#include "preprocessor/preprocessor.hpp"
#include "source_file.hpp"

#include <cstddef>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

int main(int argc, char** argv) {
    const bool preprocess_only = argc >= 2 && std::string_view(argv[1]) == "-E";
    if (argc != (preprocess_only ? 3 : 2)) {
        std::cerr << "usage: ttc [-E] <source-file>\n";
        return 1;
    }
    FileTable table{};
    const char* path = argv[preprocess_only ? 2 : 1];
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cerr << path << ": error: cannot open input file\n";
        return 1;
    }

    std::string text;
    char buffer[4096];
    while (file) {
        file.read(buffer, sizeof buffer);
        text.append(buffer, static_cast<std::size_t>(file.gcount()));
    }
    if (file.bad() || !file.eof()) {
        std::cerr << path << ": error: cannot read input file\n";
        return 1;
    }

    
    const file::FileId fid = table.add(std::string(path), text);

    const SourceFile* source = table.file(fid);
    if (source == nullptr) {
        std::cerr << "未在当前文件表内找到相应文件，fid=" << fid << '\n';
        return 1;
    }
    if (preprocess_only) {
        Arena arena;
        Preprocessor preprocessor(arena, table);
        if (!preprocessor.open_main_file(source->path())) {
            std::cerr << path << ": error: cannot open source for preprocessing\n";
            return 1;
        }
        return write_preprocessed_source(preprocessor, source->path(), std::cout, std::cerr) ? 0 : 1;
    }

    return dump_tokens(*source, std::cout, std::cerr) ? 0 : 1;
}
