#pragma once

#include "result.hpp"

#include <cstdint>

enum class ParserError : std::uint8_t {
    ExpectedReturn = 1,
    ExpectedExpression,
    ExpectedSemicolon,
    ExpectedLParen,
    ExpectedRParen,
    ExpectedLBrace,
    ExpectedRBrace,
    UnexpectedToken,
    UnexpectedEnd,
    OutOfMemory,
    NullExpr,
    Invalid,
    ExpectedInt,
    ExpectedIdentifier,
    ExpectedReturnType,
    ReturnValueInVoid,
    MainMustReturnInt,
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
);
