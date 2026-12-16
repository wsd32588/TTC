#pragma once

#include "ast/id.hpp"

struct InstTag;
struct SlotTag;
struct LabelTag;
struct ConstTag;

using InstId = ast::Id<InstTag>;
using SlotId = ast::Id<SlotTag>;
using LabelId = ast::Id<LabelTag>;
using ConstId = ast::Id<ConstTag>;
