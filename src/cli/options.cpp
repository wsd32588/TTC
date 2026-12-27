#include "options.hpp"

#include "lib/relation/relation.hpp"
#include "lib/unsupported.hpp"

#include <iomanip>
#include <ostream>
#include <string_view>
#include <system_error>

namespace cli {
namespace {
enum class Action : std::uint8_t {
#define OPTION(name, ...) name,
#include "def/cli_options.def"
#undef OPTION
};

enum class OutputKind : std::uint8_t { Dump, Emit, None };
enum class Status : std::uint8_t { Ready, Pending };

struct OptionInfo {
    Action action;
    std::string_view spelling;
    Stage stage;
    OutputKind output;
    Status status;
};

constexpr OptionInfo kOptionTable[] = {
#define OPTION(name, spelling, stage, output, status) \
    {Action::name, spelling, Stage::stage, OutputKind::output, Status::status},
#include "def/cli_options.def"
#undef OPTION
};

// Action 与表由同一份定义按相同顺序生成。诊断直接显示用户输入的选项。
constexpr const OptionInfo& option_info(Action action) {
    return kOptionTable[static_cast<std::size_t>(action)];
}

constexpr std::string_view enum_name(Action action) noexcept {
    return option_info(action).spelling;
}

constexpr auto lookup = [](std::string_view arg) -> const OptionInfo* {
    for (const auto& info : kOptionTable) {
        if (arg == info.spelling) return &info;
    }
    return nullptr;
};

constexpr relation::Relation<std::string_view, const OptionInfo*,
    relation::Multiplicity::ZeroOrOne, decltype(lookup)> action_by_spelling{lookup};

// 同一个拼写只能查到一条记录，避免第二条被静默遮蔽。
static_assert([] {
    for (const auto& info : kOptionTable) {
        if (action_by_spelling.get(info.spelling) != &info) return false;
    }
    return true;
}(), "duplicate CLI option");

constexpr std::string_view stage_name(Stage stage) {
    switch (stage) {
    case Stage::Lexer:        return "tokens";
    case Stage::Preprocessor: return "preprocessed source";
    case Stage::Parser:       return "syntax";
    case Stage::IR:           return "IR";
    case Stage::IRVerify:     return "IR";
    case Stage::MachineIR:    return "machine IR";
    case Stage::Assembly:     return "assembly";
    case Stage::Object:       return "object code";
    }
    return {};
}
} // namespace

void print_usage(std::ostream& out) {
    out << "usage: ttc [-x c|c++] [action] <source-file>\n"
           "       ttc --help\n";
}

void print_help(std::ostream& out) {
    print_usage(out);
    out << "Select one action (default " << enum_name(Action::Tokens) << ")\n";
    for (const auto& info : kOptionTable) {
        out << "  " << std::left << std::setw(18) << info.spelling;
        switch (info.output) {
        case OutputKind::Dump: out << "Dump "; break;
        case OutputKind::Emit: out << "Emit "; break;
        case OutputKind::None: out << "Check "; break;
        }
        out << stage_name(info.stage);
        if (info.status == Status::Pending) out << " [pending]";
        out << '\n';
    }
}

CodeResult<Options> parse_options(int argc, char** argv, std::ostream& diagnostics) {
    Options options;
    const OptionInfo* selected = nullptr;
    const auto invalid = std::make_error_code(std::errc::invalid_argument);
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "-x") {
            if (++i >= argc) return invalid;
            const std::string_view lang = argv[i];
            if (lang == "c") options.language = Language::C;
            else if (lang == "c++") options.language = Language::CXX;
            else return invalid;
        } else if (arg.starts_with('-')) {
            const auto* info = action_by_spelling.get(arg);
            if (!info) {
                diagnostics << "ttc: error: unknown option " << arg << '\n';
                return invalid;
            }
            if (selected) return invalid;
            selected = info;
        } else {
            if (arg.empty() || options.input) return invalid;
            options.input = argv[i];
        }
    }

    if (!options.input) return invalid;
    if (!selected) selected = &option_info(Action::Tokens);
    if (selected->status == Status::Pending) return unsupported(selected->action);
    options.stop_after = selected->stage;
    return CodeResult<Options>::Ok(options);
}
} // namespace cli
