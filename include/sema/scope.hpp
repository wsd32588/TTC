#pragma once

#include "ast/id.hpp"

#include <vector>
#include <string_view>
#include <assert.h>

struct Binding {
    std::string_view name;
    VarDeclId declaration;
};

class Scope {
public:
    void enter() {
        marks_.push_back(bindings_.size());
    }
    void leave() {
        assert(!marks_.empty());
        bindings_.resize(marks_.back());
        marks_.pop_back();
    }

    [[nodiscard]] bool bind(
        std::string_view name,
        VarDeclId id
    ) {
        assert(!marks_.empty());
        if (marks_.empty() || name.empty() || !id.valid()) {
            return false;
        }

        for (std::size_t i = marks_.back();
            i < bindings_.size(); ++i) {
            if (bindings_[i].name == name) {
                return false;
            }
        }

        bindings_.push_back(Binding{.name = name, .declaration = id});
        return true;
    }

    [[nodiscard]] VarDeclId lookup(
        std::string_view name
    )const noexcept {
        if (name.empty()) {
            return {};
        }

        for (auto it = bindings_.rbegin();
            it != bindings_.rend(); ++it) {
            if (it->name == name) {
                return it->declaration;
            }
        }

        return {};
    }
private:
    std::vector<Binding> bindings_;
    std::vector<std::size_t> marks_;
};

class ScopeGuard {
    public:
        ScopeGuard(Scope& scope) : scope_(scope) {
            scope_.enter();
        }

        ~ScopeGuard() {
            scope_.leave();
        }

        ScopeGuard(ScopeGuard&&) = delete;
        ScopeGuard& operator=(ScopeGuard&&) = delete;
        ScopeGuard(const ScopeGuard&) = delete;
        ScopeGuard& operator=(const ScopeGuard&) = delete;
private:
    Scope& scope_;
};