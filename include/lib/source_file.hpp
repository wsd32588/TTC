#pragma once

#include "lib/file_id.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
#include <deque>

struct SourcePosition {
    std::size_t line;
    std::size_t column;
};

class SourceFile {
public:
    SourceFile(std::string path, std::string text, file::FileId fid);

    std::string_view path() const noexcept { return path_; }
    std::string_view text() const noexcept { return text_; }
    
    file::FileId fid() const noexcept {return fid_;}
    // 接受 EOF 偏移。行号和字节列号均从 1 开始。
    SourcePosition position_at(std::size_t offset) const noexcept;

private:
    std::string path_;
    std::string text_;
    file::FileId fid_{};
    std::vector<std::size_t> line_starts_{0};
};

class FileTable {
public:
    FileTable() = default;
    const SourceFile* file(file::FileId fid) const noexcept;
    const SourceFile* file(std::string_view path) const noexcept;
    std::size_t size() const noexcept;
    file::FileId add(std::string path, std::string text) noexcept;
    // fid 无效或 offset 超出文件长度（含 EOF 偏移以内有效）时返回 {0, 0}。
    SourcePosition find_token(std::size_t offset, file::FileId fid = 0) const noexcept;
private:
    std::deque<SourceFile> files_{};
};
