/**
 * @file ir_module.hpp
 * @brief 按插入顺序持有若干 IRFunction 的顶层容器。
 *
 * @par 数据所有权
 * IRModule 持有 std::pmr::vector<IRFunction>，构造时注入 memory_resource；
 * 该资源只用于存放 IRFunction 对象的数组，不改变每个 IRFunction 内部容器
 * 使用的资源。add_function 以移动方式取得函数所有权，函数名和内部表随
 * IRFunction 一起转移。模块不持有 AST、源码、类型表或符号表。
 *
 * @par 与其他模块的关系
 * IRBuilder::lower_module 逐个生成函数并调用 add_function；dump_ir 按顺序
 * 打印函数头与函数体；verify 逐个函数检查；x86_64 后端通过 functions() 读取。
 *
 * @par 设计约束
 * - 函数顺序即插入顺序（当前由 IRBuilder 遍历 FuncTable::top_level() 得到）；
 *   没有名称查找、去重或重排接口，数组下标不是语言级符号身份。
 * - functions() 返回的 span 在 add_function 后失效；IRFunction 的引用/指针
 *   在模块扩容时也会失效。需要长期保存时保存下标，并在使用前重新获取。
 * - 模块不检查跨函数关系（重复符号、调用目标、签名一致性）；verify(module)
 *   也只逐函数检查。
 * - add_function 没有返回值，不能报告失败；空模块是合法状态（verify 和
 *   dump 都接受）。
 */
#pragma once

#include "ir/function.hpp"

#include <memory_resource>
#include <span>
#include <utility>
#include <vector>

class IRModule {
public:
    /// 构造空模块；mr 用于分配函数数组，必须比模块活得久（默认全局资源）。
    explicit IRModule(
        std::pmr::memory_resource* mr = std::pmr::get_default_resource()
    ) : functions_(mr) {}

    /// 返回按插入顺序排列的只读函数视图；下标不是源码函数编号。
    /// @warning 后续 add_function 或模块移动/析构会使 span 失效。
    [[nodiscard]] std::span<const IRFunction> functions() const noexcept {
        return functions_;
    }

    /// 返回可写函数视图；修改函数内容后应重新 verify 再交给后端。
    /// @warning 与只读重载相同，span 在 add_function 或模块移动后失效。
    [[nodiscard]] std::span<IRFunction> functions() noexcept {
        return functions_;
    }

    /**
     * @brief 以移动方式把已构造好的函数追加到模块末尾。
     * @param function 要转移所有权的函数；调用后其内容由模块中的元素持有。
     * @pre function 已完整构建；本函数不验证、不检查重名，也不保留调用方引用。
     * @post 成功时 functions().size() 加一，末尾是移动后的函数；已有函数的值
     *       不变，但此前取得的 span 和引用全部失效。
     * @warning 分配失败不在接口中报告；调用方应等整个模块构建成功后再发布它。
     */
    void add_function(IRFunction&& function) {
        functions_.push_back(std::move(function));
    }

private:
    std::pmr::vector<IRFunction> functions_; ///< 函数数组；元素顺序即遍历和输出顺序。
};
