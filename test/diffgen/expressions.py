"""Expression AST, rendering, C-semantics evaluation, and Hypothesis strategies."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Mapping, Sequence, Union

from hypothesis import strategies as st

from .types import (
    CIntType,
    I32,
    INT_MAX,
    INT_MIN,
    LiteralError,
    UnsafeOperation,
    binary_op,
    literal_type,
    unary_op,
)


@dataclass(frozen=True)
class Literal:
    value: int
    suffix: str


@dataclass(frozen=True)
class VarRef:
    name: str


@dataclass(frozen=True)
class Unary:
    op: str
    operand: "Expr"


@dataclass(frozen=True)
class Binary:
    op: str
    lhs: "Expr"
    rhs: "Expr"


@dataclass(frozen=True)
class Paren:
    inner: "Expr"


Expr = Union[Literal, VarRef, Unary, Binary, Paren]

UNARY_OPS = ("+", "-", "~")
BINARY_OPS = ("+", "-", "*", "/", "%")

# TTC accepts these suffix spellings (case-insensitive except mixed lL/Ll).
SUFFIXES = (
    "",
    "u", "U",
    "l", "L",
    "ll", "LL",
    "ul", "UL", "lu", "LU",
    "ull", "ULL", "llu", "LLU",
)

# Values that exercise 32/64-bit signed/unsigned boundaries.  The actual
# literal type still follows TTC's first-fitting-type rule for the suffix.
EDGE_VALUES = (
    0, 1, 2, 7, 10, 31, 32, 127, 128, 255, 256, 1000,
    (1 << 31) - 1,
    1 << 31,
    (1 << 32) - 1,
    1 << 32,
    (1 << 63) - 1,
    1 << 63,
    (1 << 64) - 1,
)

EDGE_VALUES_BY_SUFFIX: dict[str, tuple[int, ...]] = {}
for _suffix in SUFFIXES:
    _valid = []
    for _value in EDGE_VALUES:
        try:
            literal_type(_value, _suffix)
        except LiteralError:
            continue
        _valid.append(_value)
    EDGE_VALUES_BY_SUFFIX[_suffix] = tuple(_valid)

# Boundary constants as ready-made expressions.  Negative boundaries are
# represented with unary minus, exactly as C source would spell them.
BOUNDARY_EXPRESSIONS: tuple["Expr", ...] = (
    Literal(0, ""),
    Literal(1, ""),
    Unary("-", Literal(1, "")),
    Literal((1 << 31) - 1, ""),
    Unary("-", Literal(1 << 31, "")),
    Literal((1 << 32) - 1, "u"),
    Unary("-", Literal(1, "u")),
    Literal((1 << 63) - 1, "ll"),
    Literal((1 << 64) - 1, "ull"),
    Unary("~", Literal(0, "")),
)
BOUNDARY_LEAF_EXPRESSIONS = tuple(
    expr for expr in BOUNDARY_EXPRESSIONS if isinstance(expr, Literal))
BOUNDARY_UNARY_EXPRESSIONS = tuple(
    expr for expr in BOUNDARY_EXPRESSIONS if isinstance(expr, Unary))

# Fixed index range for selecting a variable out of the currently visible
# environment.  Keeping the strategy's integer range independent of the
# dynamically-sized environment makes shrinking safer and deterministic.
VAR_SELECT_SLOTS = 64


def _literal_value(expr: Literal) -> tuple[CIntType, int]:
    type_ = literal_type(expr.value, expr.suffix)
    return type_, expr.value


def expression_type(expr: Expr, env: Mapping[str, int]) -> CIntType:
    if isinstance(expr, Literal):
        return literal_type(expr.value, expr.suffix)
    if isinstance(expr, VarRef):
        if expr.name not in env:
            raise ValueError(f"variable {expr.name!r} is not defined")
        return I32
    if isinstance(expr, Unary):
        return unary_op(expr.op, *eval_expression(expr.operand, env))[0]
    if isinstance(expr, Binary):
        lhs_type, lhs_value = eval_expression(expr.lhs, env)
        rhs_type, rhs_value = eval_expression(expr.rhs, env)
        return binary_op(expr.op, lhs_type, lhs_value, rhs_type, rhs_value)[0]
    if isinstance(expr, Paren):
        return expression_type(expr.inner, env)
    raise TypeError(f"unknown expression node {type(expr).__name__}")


def eval_expression(expr: Expr, env: Mapping[str, int]) -> tuple[CIntType, int]:
    if isinstance(expr, Literal):
        return _literal_value(expr)
    if isinstance(expr, VarRef):
        if expr.name not in env:
            raise ValueError(f"variable {expr.name!r} is not defined")
        value = env[expr.name]
        if not INT_MIN <= value <= INT_MAX:
            raise UnsafeOperation("variable value is outside int range")
        return I32, value
    if isinstance(expr, Unary):
        operand_type, operand_value = eval_expression(expr.operand, env)
        return unary_op(expr.op, operand_type, operand_value)
    if isinstance(expr, Binary):
        lhs_type, lhs_value = eval_expression(expr.lhs, env)
        rhs_type, rhs_value = eval_expression(expr.rhs, env)
        return binary_op(expr.op, lhs_type, lhs_value, rhs_type, rhs_value)
    if isinstance(expr, Paren):
        return eval_expression(expr.inner, env)
    raise TypeError(f"unknown expression node {type(expr).__name__}")


def eval_expression_values(
    expr: Expr,
    envs: Sequence[Mapping[str, int]],
) -> tuple[int, ...]:
    """Evaluate an expression against every argument-set environment."""
    return tuple(eval_expression(expr, env)[1] for env in envs)


def referenced_names(expr: Expr) -> frozenset[str]:
    """Names of all variable/parameter references in an expression tree."""
    if isinstance(expr, Literal):
        return frozenset()
    if isinstance(expr, VarRef):
        return frozenset((expr.name,))
    if isinstance(expr, Unary):
        return referenced_names(expr.operand)
    if isinstance(expr, Binary):
        return referenced_names(expr.lhs) | referenced_names(expr.rhs)
    if isinstance(expr, Paren):
        return referenced_names(expr.inner)
    raise TypeError(f"unknown expression node {type(expr).__name__}")


def int_const_expression(value: int) -> Expr:
    """Render an int constant with a safe negative spelling when needed."""
    if value < 0:
        return Unary("-", Literal(-value, ""))
    return Literal(value, "")


def _normalize_envs(
    env: Mapping[str, int] | None,
    envs: Sequence[Mapping[str, int]] | None,
) -> tuple[Mapping[str, int], ...]:
    if env is not None and envs is not None:
        raise ValueError("pass either env or envs, not both")
    if envs is not None:
        result = tuple(envs)
    else:
        result = (env if env is not None else {},)
    if not result:
        raise ValueError("at least one environment is required")
    names = tuple(sorted(result[0]))
    for other in result[1:]:
        if tuple(sorted(other)) != names:
            raise ValueError("all environments must expose the same variables")
    return result


def render_expr(expr: Expr) -> str:
    if isinstance(expr, Literal):
        return f"{expr.value}{expr.suffix}"
    if isinstance(expr, VarRef):
        return expr.name
    if isinstance(expr, Unary):
        operand = render_expr(expr.operand)
        # Parenthesize a compound operand so unary minus never forms an
        # ambiguous token sequence and unary precedence stays explicit.
        if isinstance(expr.operand, (Unary, Binary)):
            operand = f"({operand})"
        return f"{expr.op}{operand}"
    if isinstance(expr, Binary):
        precedence = 2 if expr.op in ("*", "/", "%") else 1

        def child_text(child: Expr, is_right: bool) -> str:
            text = render_expr(child)
            if isinstance(child, Binary):
                child_precedence = 2 if child.op in ("*", "/", "%") else 1
                if child_precedence < precedence or (
                    is_right and child_precedence == precedence
                ):
                    return f"({text})"
            return text

        return f"{child_text(expr.lhs, False)} {expr.op} {child_text(expr.rhs, True)}"
    if isinstance(expr, Paren):
        return f"({render_expr(expr.inner)})"
    raise TypeError(f"unknown expression node {type(expr).__name__}")


def expression_depth(expr: Expr) -> int:
    if isinstance(expr, (Literal, VarRef)):
        return 0
    if isinstance(expr, (Unary, Paren)):
        return 1 + expression_depth(expr.operand if isinstance(expr, Unary) else expr.inner)
    if isinstance(expr, Binary):
        return 1 + max(expression_depth(expr.lhs), expression_depth(expr.rhs))
    raise TypeError(f"unknown expression node {type(expr).__name__}")


@st.composite
def literal_strategy(draw: st.DrawFn) -> Literal:
    suffix = draw(st.sampled_from(SUFFIXES))
    kind = draw(st.integers(min_value=0, max_value=9))
    if kind < 5:
        value = draw(st.integers(min_value=0, max_value=50))
    elif kind < 8:
        value = draw(st.integers(min_value=0, max_value=100000))
    else:
        value = draw(st.sampled_from(EDGE_VALUES_BY_SUFFIX[suffix]))
    return Literal(value, suffix)


@st.composite
def _variable_ref_strategy(
    draw: st.DrawFn,
    envs: Sequence[Mapping[str, int]],
) -> VarRef:
    names = tuple(sorted(envs[0]))
    index = draw(st.integers(min_value=0, max_value=VAR_SELECT_SLOTS - 1))
    return VarRef(names[index % len(names)])


@st.composite
def _leaf_strategy(
    draw: st.DrawFn,
    envs: Sequence[Mapping[str, int]],
) -> Expr:
    kind = draw(st.integers(min_value=0, max_value=9))
    if kind < 6:
        return draw(literal_strategy())
    if kind < 8:
        return draw(st.sampled_from(BOUNDARY_LEAF_EXPRESSIONS))
    if envs[0]:
        return draw(_variable_ref_strategy(envs))
    return draw(literal_strategy())


def _safe_unary(
    op: str,
    operand: Expr,
    envs: Sequence[Mapping[str, int]],
) -> Expr:
    try:
        for env in envs:
            unary_op(op, *eval_expression(operand, env))
    except UnsafeOperation:
        # Simplest valid expression that has no undefined behavior.
        return operand
    return Unary(op, operand)


def _safe_binary(
    op: str,
    lhs: Expr,
    rhs: Expr,
    envs: Sequence[Mapping[str, int]],
) -> Expr:
    lhs_type = expression_type(lhs, envs[0])
    rhs_type = expression_type(rhs, envs[0])
    lhs_values = eval_expression_values(lhs, envs)
    rhs_values = eval_expression_values(rhs, envs)
    try:
        for lhs_value, rhs_value in zip(lhs_values, rhs_values):
            binary_op(op, lhs_type, lhs_value, rhs_type, rhs_value)
    except UnsafeOperation:
        if op in ("/", "%"):
            # Keep the division/modulo operator in the generated language, but
            # replace an unsafe divisor such as zero or -1 with literal 1.
            one = Literal(1, "")
            try:
                for lhs_value in lhs_values:
                    binary_op(op, lhs_type, lhs_value, *eval_expression(one, envs[0]))
            except UnsafeOperation:
                return lhs
            return Binary(op, lhs, one)
        # A signed +,-,* overflow is avoided by dropping the operation.
        return lhs
    return Binary(op, lhs, rhs)


@st.composite
def expression_strategy(
    draw: st.DrawFn,
    env: Mapping[str, int] | None = None,
    depth: int = 4,
    *,
    envs: Sequence[Mapping[str, int]] | None = None,
) -> Expr:
    """Generate an expression tree of at most ``depth`` nested operations."""
    visible = _normalize_envs(env, envs)
    if depth <= 0:
        return draw(_leaf_strategy(visible))

    kind = draw(st.integers(min_value=0, max_value=9))
    if kind <= 2:
        return draw(_leaf_strategy(visible))
    if kind == 3:
        inner = draw(expression_strategy(envs=visible, depth=depth - 1))
        return Paren(inner)
    if kind == 4:
        return draw(st.sampled_from(BOUNDARY_UNARY_EXPRESSIONS))
    if kind <= 6:
        op = draw(st.sampled_from(UNARY_OPS))
        operand = draw(expression_strategy(envs=visible, depth=depth - 1))
        return _safe_unary(op, operand, visible)

    op = draw(st.sampled_from(BINARY_OPS))
    lhs = draw(expression_strategy(envs=visible, depth=depth - 1))
    rhs = draw(expression_strategy(envs=visible, depth=depth - 1))
    return _safe_binary(op, lhs, rhs, visible)


@st.composite
def int_range_expression_strategy(
    draw: st.DrawFn,
    env: Mapping[str, int] | None = None,
    depth: int = 4,
    *,
    envs: Sequence[Mapping[str, int]] | None = None,
) -> Expr:
    """Expression whose value is representable as C ``int``.

    A few retries avoid turning most out-of-range boundary/suffix expressions
    into the same ``0`` source (which ruins uniqueness).  The fallback leaf is
    still a safe int expression.  The underlying expression strategy already
    guarantees that no intermediate operation is undefined.
    """
    visible = _normalize_envs(env, envs)
    for _ in range(3):
        expr = draw(expression_strategy(envs=visible, depth=depth))
        try:
            values = eval_expression_values(expr, visible)
        except UnsafeOperation:
            continue
        if all(INT_MIN <= value <= INT_MAX for value in values):
            return expr
    if visible[0] and draw(st.integers(min_value=0, max_value=1)) == 0:
        return draw(_variable_ref_strategy(visible))
    return Literal(draw(st.integers(min_value=0, max_value=20)), "")


@st.composite
def int_expression_with_reference_strategy(
    draw: st.DrawFn,
    envs: Sequence[Mapping[str, int]],
    required_name: str,
    depth: int = 4,
    require_change_from: Sequence[int] | None = None,
) -> Expr:
    """Generate a safe int expression that reads ``required_name``.

    If Hypothesis draws a tree that does not mention the required variable (or
    does not change it when ``require_change_from`` is supplied), fall back to
    a direct read or its bitwise complement.  Both fallbacks are safe for all
    int values and preserve the data-dependency property.
    """
    env_list = _normalize_envs(None, envs)
    if required_name not in env_list[0]:
        raise ValueError(f"required variable {required_name!r} is not visible")
    expr = draw(int_range_expression_strategy(envs=env_list, depth=depth))
    if required_name in referenced_names(expr):
        if require_change_from is None:
            return expr
        if eval_expression_values(expr, env_list) != tuple(require_change_from):
            return expr
    if require_change_from is not None:
        return Unary("~", VarRef(required_name))
    return VarRef(required_name)
