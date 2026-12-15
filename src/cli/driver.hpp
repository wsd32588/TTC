#pragma once

#include <iosfwd>

namespace cli {
int run(int argc, char** argv, std::ostream& output, std::ostream& diagnostics);
} // namespace cli
