/**
 * @file parser_error.hpp
 * @brief Parser 阶段的错误码及其 "parser" std::error_category 文本映射。
 *
 * Parser 通过 CodeResult 模板返回错误；make_error_code(ParserError) 把枚举值
 * 包装成 std::error_code（Debug 构建再由 Diagnostic 记录首次产生位置）。
 * 只有枚举值和 DEFINE_ERROR_ENUM 的 switch 分支需要保持一致，新增错误码时
 * 必须同时补充文本映射。
 */

#pragma once

#include "lib/result.hpp"

#include <cstdint>

/**
 * @brief 解析器检测到的语法/局部语义错误。
 *
 * 这些错误码只描述 Parser 当前能够识别的失败；语义检查、求值和 IR
 * 生成阶段的错误由各自模块的 error_code 类别返回。
 */
enum class ParserError : std::uint8_t {
    ExpectedReturn = 1,       ///< return_stmt 入口不是 'return'。
    ExpectedExpression,       ///< primary/表达式起点无法构成表达式，或整数字面量/后缀非法。
    ExpectedSemicolon,        ///< return、表达式、局部/标签声明、do...while 尾、for 头或 break/continue 缺少 ';'。
    ExpectedLParen,           ///< 函数调用、if/while/do/for 条件或形参表缺少 '('。
    ExpectedRParen,           ///< 括号表达式、函数调用、if/while/do/for 条件或形参表缺少 ')'。
    ExpectedLBrace,           ///< struct/enum 标签体、局部 struct 初始化器、函数体、复合语句或命名空间体缺少 '{'。
    ExpectedRBrace,           ///< enum 标签体或命名空间体缺少 '}'（复合语句在文件尾缺 '}' 用 UnexpectedEnd）。
    UnexpectedToken,          ///< 通用非法 token 错误码；当前解析路径未直接返回。
    UnexpectedEnd,            ///< 复合语句在到达文件尾前缺少 '}'。
    OutOfMemory,              ///< 表达式节点或 record_local 的对象/字段创建失败；checked_id 把无效 ExprId 也映射到这里，不一定是真正内存耗尽。
    NullExpr,                 ///< 通用空表达式错误码；当前解析路径未直接返回。
    Invalid,                  ///< 通用状态或局部语义错误：赋值左值不是 DeclRef、通常算术转换失败、重复局部绑定、void 形参位置、表追加失败等。
    ExpectedInt,              ///< type_specifier 未匹配到受支持的基本类型，或 struct 字段不是 int。
    ExpectedIdentifier,       ///< identifier() 期望 Identifier。
    ExpectedReturnType,       ///< 函数定义开头既不是 'int' 也不是 'void'。
    ReturnValueInVoid,        ///< void 函数返回形式后出现了表达式。
    MainMustReturnInt,        ///< 全局命名空间的 main 返回类型不是 int。
    DuplicateParameter,       ///< 同一形参表内出现重复名字。
    UndeclaredIdentifier,     ///< 表达式中的标识符既不在当前作用域，也不是枚举常量或当前命名空间中的函数。
    DuplicateTag,             ///< struct/enum 标签重定义（C 的标签共用一个命名空间）。
    UnknownTag,               ///< 局部声明引用了不存在的 struct/enum 标签，或标签种类不匹配。
    DuplicateMember,          ///< 同一 struct 内字段重名。
    UnknownMember,            ///< 记录对象后引用了不存在的字段。
    ExpectedMemberAccess,     ///< 记录类型变量后缺少 '.'。
    InvalidEnumerator,        ///< 枚举项显式值不是不带前导零的十进制整数，或超出 int 范围。
    DuplicateName,            ///< 枚举常量重名/与函数名冲突，或局部 struct 对象名在当前作用域重复。
    InvalidInitializer,       ///< 局部 struct 初始化器缺逗号、字段过多或缺少 '}'。
    ExpectedWhile,            ///< do 的循环体后缺少 while。
    BreakOutsideLoop,         ///< break 出现在循环体外（loop_depth_ 为 0）。
    ContinueOutsideLoop,      ///< continue 出现在循环体外（loop_depth_ 为 0）。
    ExpectedFor,              ///< for_stmt 入口不是 'for'。
    NotCallable,              ///< 标量变量、记录字段或枚举常量后跟 '('，尝试调用非函数名。
    ArgumentCountMismatch,    ///< 直接调用的实参数量与函数形参数量不一致。
    VoidValue,                ///< void 表达式用于需要值的位置（赋值右值、初始化器、实参、条件、返回值和一元运算操作数）。
    OverloadUnsupported,      ///< 当前命名空间内存在多个同名函数候选，暂不做重载决议。
};

DEFINE_ERROR_ENUM(ParserError, "parser",
    case ParserError::ExpectedReturn:
        return "expected return";
    case ParserError::ExpectedExpression:
        return "expected expression";
    case ParserError::ExpectedSemicolon:
        return "expected ;";
    case ParserError::ExpectedLParen:
        return "expected '('";
    case ParserError::ExpectedRParen:
        return "expected ')'";
    case ParserError::ExpectedLBrace:
        return "expected '{'";
    case ParserError::ExpectedRBrace:
        return "expected '}'";
    case ParserError::UnexpectedToken:
        return "unexpected token";
    case ParserError::UnexpectedEnd:
        return "unexpected end of file";
    case ParserError::OutOfMemory:
        return "out of memory";
    case ParserError::NullExpr:
        return "node is null";
    case ParserError::Invalid:
        return "invalid";
    case ParserError::ExpectedInt:
        return "expected 'int'";
    case ParserError::ExpectedIdentifier:
        return "expected identifier";
    case ParserError::ExpectedReturnType:
        return "expected 'int' or 'void' as function return type";
    case ParserError::ReturnValueInVoid:
        return "void function cannot return a value";
    case ParserError::MainMustReturnInt:
        return "main must return int";
    case ParserError::DuplicateParameter:
        return "duplicate parameter";
    case ParserError::UndeclaredIdentifier:
        return "undeclared identifier";
    case ParserError::DuplicateTag:
        return "redefinition of struct or enum tag";
    case ParserError::UnknownTag:
        return "unknown or mismatched struct or enum tag";
    case ParserError::DuplicateMember:
        return "duplicate struct member";
    case ParserError::UnknownMember:
        return "unknown struct member";
    case ParserError::ExpectedMemberAccess:
        return "expected '.' after struct object";
    case ParserError::InvalidEnumerator:
        return "expected decimal enumerator value in int range";
    case ParserError::DuplicateName:
        return "redefinition of identifier";
    case ParserError::InvalidInitializer:
        return "invalid struct initializer";
    case ParserError::ExpectedWhile:
        return "expected while";
    case ParserError::BreakOutsideLoop:
        return "break outside loop";
    case ParserError::ContinueOutsideLoop:
        return "continue outside loop";
    case ParserError::ExpectedFor:
        return "expected for";
    case ParserError::NotCallable:
        return "called object is not a function";
    case ParserError::ArgumentCountMismatch:
        return "wrong number of arguments in function call";
    case ParserError::VoidValue:
        return "void expression used where a value is required";
    case ParserError::OverloadUnsupported:
        return "overloaded function calls are not supported";
);
