#pragma once

#include "token.hpp"
#include "file_id.hpp"

#include <cstdint>
#include <string_view>

// 单向共享链表，记录当前 Token 已经由哪些宏展开过（防 #define A A 死循环）
struct HideNode {
    std::string_view macro_name;
    const HideNode* next{nullptr};
};

struct PPToken {
    TokenKind kind{TokenKind::Invalid};
    std::size_t offset{};
    file::FileId file_id{0}; // 0 = Arena 动态合成；>=1 = 源文件表索引
    std::uint32_t line{1};    // 物理行号
    std::string_view text{};  // 指向源文件缓冲区或 Arena 合成字符串
    const HideNode* hide_set{nullptr};
};
