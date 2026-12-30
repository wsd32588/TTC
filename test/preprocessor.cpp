#include "lib/arena.hpp"
#include "lib/source_file.hpp"
#include "preprocessor/preprocessor.hpp"

#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {
bool preprocess_text(std::string_view source, std::string& joined, bool& saw_invalid,
                     Language lang = Language::C) {
    FileTable files;
    Arena arena;
    Preprocessor pp(arena, files, lang);
    if (files.add("macro.c", std::string(source)) == 0) return false;
    if (!pp.open_main_file("macro.c")) return false;

    joined.clear();
    saw_invalid = false;
    for (std::size_t steps = 0; steps < 4096; ++steps) {
        const PPToken tok = pp.next_token();
        if (tok.kind == TokenKind::End) return true;
        if (tok.kind == TokenKind::Invalid) {
            saw_invalid = true;
            return true;
        }
        if (!joined.empty()) joined.push_back(' ');
        joined.append(tok.text);
    }
    return false; // 超过步数上限视为死循环失败
}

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

bool check_macro_expansions() {
    struct Case {
        std::string_view name;
        std::string_view source;
        std::string_view expected;
    };
    constexpr Case cases[] = {
        {"nested", "#define A B\n#define B 1\nA\n", "1"},
        {"empty_arg", "#define ID(x) x\n3 ID() 4\n", "3 4"},
        {"empty_obj", "#define EMPTY\n3 EMPTY 4\n", "3 4"},
        {"noarg", "#define F() 7\nF()\n", "7"},
        {"bare_fn", "#define F() 7\nF + 1\n", "F + 1"},
        {"empty_body", "#define DROP(x)\nDROP(7) 8\n", "8"},
        {"self_obj", "#define A A\nA\n", "A"},
        {"cycle_obj", "#define A B\n#define B A\nA B\n", "A B"},
        {"self_fn", "#define F(x) F(x)\nF(1)\n", "F ( 1 )"},
        {"cycle_fn", "#define F(x) G(x)\n#define G(x) F(x)\nF(1)\n", "F ( 1 )"},
        {"prescan", "#define ID(x) x\nID(ID(7))\n", "7"},
        {"id_of_id", "#define ID(x) x\nID(ID)(7)\n", "ID ( 7 )"},
        {"inside", "#define F(x) x\n#define M F(8)\nM + 1\n", "8 + 1"},
        {"across", "#define F(x) x\n#define M F\nM(8) + 1\n", "8 + 1"},
        {"cross_split", "#define F(a,b) a+b\n#define M F(1\nM, 2)\n", "1 + 2"},
        {"bounded", "#define F(x) x\n#define ID(x) x\nID(F)(7)\n", "7"},
        {"forward", "#define PAIR 2,3\n#define ADD(a,b) a+b\n#define WRAP(x) ADD(x)\nWRAP(PAIR)\n", "2 + 3"},
        {"nested_commas", "#define F(a,b) a + b\nF((1, 2), 3)\n", "( 1 , 2 ) + 3"},
        {"hides_intersection", "#define A F\n#define F(x) A\nA(0)\n", "F"},
        {"unused_arg", "#define F(x,y) 0\n#define DROP(x)\nDROP(F(1)) 8\n", "8"},
        {"empty_expanded_arg", "#define EMPTY\n#define ID(x) x\n1 ID(EMPTY) 2\n", "1 2"},
        {"obj_paren_space", "#define OBJ (1 + 2)\nOBJ\n", "( 1 + 2 )"},
        {"line_obj", "#define L __LINE__\nL\n__LINE__\n", "2 3"},
        {"line_fn", "#define L(x) __LINE__\nL(1)\n", "2"},
        {"line_arg", "#define ID(x) x\nID(\n__LINE__\n)\n", "3"},
        {"hash_not_directive", "#define H #define X 1\nH\nX\n", "# define X 1 X"},
    };

    int failures = 0;
    for (const auto& c : cases) {
        std::string got;
        bool invalid = false;
        if (!preprocess_text(c.source, got, invalid) || invalid || got != c.expected) {
            std::cerr << "Macro case '" << c.name << "' failed: invalid=" << invalid
                      << " got='" << got << "' expected='" << c.expected << "'\n";
            ++failures;
        }
    }
    return failures == 0;
}

bool check_source_locations() {
    // 验证替换体 token 使用调用点行号/文件，实参 token 保留各自原始行号/偏移/文件。
    const std::string_view src =
        "#define WRAP(x) 10 + x + __LINE__\n"
        "WRAP(\n"
        "  42\n"
        ")\n";
    FileTable files;
    Arena arena;
    Preprocessor pp(arena, files, Language::C);
    const auto fid = files.add("loc.c", std::string(src));
    if (fid == 0 || !pp.open_main_file("loc.c")) return false;

    std::vector<PPToken> tokens;
    for (;;) {
        const PPToken tok = pp.next_token();
        if (tok.kind == TokenKind::End) break;
        if (tok.kind == TokenKind::Invalid) return false;
        tokens.push_back(tok);
    }
    // 期望: 10(line 2) +(line 2) 42(line 3) +(line 2) 2(line 2)
    if (tokens.size() != 5) {
        std::cerr << "Unexpected token count in check_source_locations: " << tokens.size() << '\n';
        return false;
    }
    const std::size_t expected_42_offset = src.find("42");
    if (tokens[0].text != "10" || tokens[0].line != 2 || tokens[0].file_id != fid ||
        tokens[1].text != "+" || tokens[1].line != 2 ||
        tokens[2].text != "42" || tokens[2].line != 3 ||
        tokens[2].offset != expected_42_offset || tokens[2].file_id != fid ||
        tokens[3].text != "+" || tokens[3].line != 2 ||
        tokens[4].text != "2" || tokens[4].line != 2 || tokens[4].file_id != fid) {
        std::cerr << "Unexpected locations after macro expansion\n";
        return false;
    }
    return true;
}

bool check_macro_errors() {
    constexpr std::string_view bad_cases[] = {
        // 定义期形参错误
        "#define F(1) 2\nF(1)\n",
        "#define F(a, a) a\nF(1, 2)\n",
        "#define F(a,) a\nF(1)\n",
        "#define F(,a) a\nF(1)\n",
        "#define F(a b) a\nF(1)\n",
        "#define F(a\n1\n",
        "#define F((a)) a\nF(1)\n",
        // 调用期实参数量与闭合错误
        "#define F() 7\nF(1)\n",
        "#define F() 7\nF(,)\n",
        "#define ADD(a, b) a + b\nADD(1)\n",
        "#define ADD(a, b) a + b\nADD(1, 2, 3)\n",
        "#define ID(x) x\nID(1\n",
        // 实参预展开内的错误必须传播
        "#define F(x, y) 0\n#define USE(a) a\nUSE(F(1))\n",
    };

    int failures = 0;
    for (const auto src : bad_cases) {
        std::string got;
        bool invalid = false;
        if (!preprocess_text(src, got, invalid) || !invalid) {
            std::cerr << "Expected Invalid token for bad macro input:\n" << src;
            ++failures;
        }
    }
    return failures == 0;
}
} // namespace

int main(int argc, char** argv) {
    const char* work_dir = argc >= 2 ? argv[1] : ".";
    int failures = 0;
    if (!check_file_table()) ++failures;
    if (!check_reopen_clears_state()) ++failures;
    if (!check_push_file(work_dir)) ++failures;
    if (!check_macro_expansions()) ++failures;
    if (!check_source_locations()) ++failures;
    if (!check_macro_errors()) ++failures;
    return failures != 0;
}
