#pragma once

#include <iosfwd>

class IRFunction;

void dump_ir(const IRFunction& fn, std::ostream& out);