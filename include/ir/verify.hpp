#pragma once
#include "result.hpp"

class IRFunction;
class IRModule;

CodeResult<void> verify(const IRFunction& fn);
CodeResult<void> verify(const IRModule& module);
