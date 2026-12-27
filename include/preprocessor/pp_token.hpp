#pragma once

#include "lib/file_id.hpp"
#include "lexer/token.hpp"

#include <cstdint>
#include <string_view>

struct HideNode;

struct PPToken {
    TokenKind kind{TokenKind::Invalid};
    std::size_t offset{};
    file::FileId file_id{0}; // 0 = Arena 动态合成；>=1 = 源文件表索引
    std::uint32_t line{1};    // 物理行号
    std::string_view text{};  // 指向源文件缓冲区或 Arena 合成字符串
    const HideNode* hide_set{nullptr};
};
