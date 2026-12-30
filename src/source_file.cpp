#include "lib/source_file.hpp"

#include <algorithm>
#include <cassert>
#include <utility>

SourceFile::SourceFile(std::string path, std::string text, file::FileId fid)
    : path_(std::move(path)), text_(std::move(text)) {
    for (std::size_t offset = 0; offset < text_.size(); ++offset) {
        if (text_[offset] == '\n') {
            line_starts_.push_back(offset + 1);
        }
    }
    fid_ = fid;
}

SourcePosition SourceFile::position_at(std::size_t offset) const noexcept {
    assert(offset <= text_.size());
    const auto next_line = std::upper_bound(line_starts_.begin(), line_starts_.end(), offset);
    const auto line = static_cast<std::size_t>(next_line - line_starts_.begin());
    return {line, offset - line_starts_[line - 1] + 1};
}

const SourceFile* FileTable::file(file::FileId fid) const noexcept {
    if (fid == 0 || fid > files_.size()) {
        return nullptr;
    }
    return &files_[fid - 1];
}

const SourceFile* FileTable::file(std::string_view path) const noexcept {
    for (const auto& source : files_) {
        if (source.path() == path) {
            return &source;
        }
    }
    return nullptr;
}

std::size_t FileTable::size() const noexcept {
    return files_.size();
}

file::FileId FileTable::add(
    std::string path,
    std::string text
) noexcept {
    if (path.empty()) {
        return 0;
    }

    const file::FileId fid = files_.size() + 1;
    files_.emplace_back(std::move(path), std::move(text), fid);

    return fid;
}

SourcePosition FileTable::find_token(
    std::size_t offset,
    file::FileId fid
) const noexcept {
    const SourceFile* tmp_file = file(fid);
    if (tmp_file == nullptr || offset > tmp_file->text().size()) {
        return {0, 0};
    }

    return tmp_file->position_at(offset);
}
