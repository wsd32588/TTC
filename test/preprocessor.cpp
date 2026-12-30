#include "lib/arena.hpp"
#include "lib/source_file.hpp"
#include "preprocessor/preprocessor.hpp"

#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {
bool check_file_table() {
    FileTable files;
    if (files.add("", "ignored") != 0) return false;
    const auto fid = files.add("sample.c", "ab\ncd");
    if (fid != 1 || files.size() != 1) return false;

    const auto p0 = files.find_token(0, fid);
    const auto p_nl = files.find_token(2, fid);
    const auto p_c = files.find_token(3, fid);
    const auto p_eof = files.find_token(5, fid);
    if (p0.line != 1 || p0.column != 1 ||
        p_nl.line != 1 || p_nl.column != 3 ||
        p_c.line != 2 || p_c.column != 1 ||
        p_eof.line != 2 || p_eof.column != 3) {
        std::cerr << "Unexpected valid positions from FileTable::find_token\n";
        return false;
    }

    // 非法 FileId（0 或越界）以及越界 offset 必须返回 {0, 0}。
    for (const auto bad : {
             files.find_token(0, 0),
             files.find_token(0, 2),
             files.find_token(0, 99),
             files.find_token(6, fid),
         }) {
        if (bad.line != 0 || bad.column != 0) {
            std::cerr << "Expected {0, 0} for invalid FileTable::find_token query\n";
            return false;
        }
    }
    return true;
}

bool check_reopen_clears_state() {
    FileTable files;
    Arena arena;
    Preprocessor pp(arena, files, Language::C);
    const auto fid_a = files.add("a.c", "#define TWO 1 + 2\nTWO\n");
    const auto fid_b = files.add("b.c", "TWO __LINE__\n");
    if (fid_a == 0 || fid_b == 0) return false;

    if (!pp.open_main_file("a.c")) return false;
    const PPToken first = pp.next_token();
    if (first.kind != TokenKind::Integer || first.text != "1") {
        std::cerr << "Expected first expanded token '1' from a.c\n";
        return false;
    }

    // 重开新文件时：不能残留 a.c 的 "+ 2"，用户宏 TWO 应被清除，内置宏 __LINE__ 保留。
    if (!pp.open_main_file("b.c")) return false;
    std::vector<PPToken> tokens;
    for (;;) {
        const PPToken tok = pp.next_token();
        if (tok.kind == TokenKind::End) break;
        tokens.push_back(tok);
    }
    if (tokens.size() != 2 ||
        tokens[0].kind != TokenKind::Identifier || tokens[0].text != "TWO" ||
        tokens[0].file_id != fid_b ||
        tokens[1].kind != TokenKind::Integer || tokens[1].text != "1" ||
        tokens[1].file_id != fid_b) {
        std::cerr << "Reopening file leaked previous expansion or broke macros\n";
        return false;
    }
    return true;
}

bool check_push_file(const char* work_dir) {
    const std::string sample_path = std::string(work_dir) + "/push_sample.c";
    {
        std::ofstream out(sample_path, std::ios::binary);
        out << "int x;\n";
        if (!out) return false;
    }

    FileTable files;
    Arena arena;
    Preprocessor pp(arena, files, Language::C);
    if (pp.push_file("")) return false;
    if (pp.push_file(std::string(work_dir) + "/does_not_exist_12345.c")) return false;
    if (!pp.push_file(sample_path)) return false;

    const PPToken t1 = pp.next_token();
    const PPToken t2 = pp.next_token();
    const PPToken t3 = pp.next_token();
    const PPToken t4 = pp.next_token();
    return t1.kind == TokenKind::KwInt && t1.line == 1 &&
           t2.kind == TokenKind::Identifier && t2.text == "x" &&
           t3.kind == TokenKind::Semicolon &&
           t4.kind == TokenKind::End;
}
} // namespace

int main(int argc, char** argv) {
    const char* work_dir = argc >= 2 ? argv[1] : ".";
    int failures = 0;
    if (!check_file_table()) ++failures;
    if (!check_reopen_clears_state()) ++failures;
    if (!check_push_file(work_dir)) ++failures;
    return failures != 0;
}
