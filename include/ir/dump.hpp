#pragma once

#include <iosfwd>

class IRFunction;
class IRModule;

void dump_ir(const IRFunction& fn, std::ostream& out);
void dump_ir(const IRModule& module, std::ostream& out);
