#pragma once

#include "result.hpp"
#include <cstdint>
enum class ParserError : std::uint8_t{
    ExpectedReturn = 1,
    ExpectedExpression,
    ExpectedSemicolon,
    ExpectedLParen,
    ExpectedRParen,
    ExceptedLBarce,
    ExceptedRBarce,
    UnexpectedToken,
    UnexpectedEnd,
    OutOfMemory,
    NullExpr,
    Invalid,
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
    case ParserError::ExceptedLBarce:
        return "expected '{'";
    case ParserError::ExceptedRBarce:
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
);