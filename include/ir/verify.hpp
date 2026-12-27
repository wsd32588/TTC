#pragma once
#include "lib/result.hpp"

class IRFunction;
class IRModule;

CodeResult<void> verify(const IRFunction& fn);
CodeResult<void> verify(const IRModule& module);
