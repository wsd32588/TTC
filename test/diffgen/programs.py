"""Programs with local declarations, assignments, and nested blocks.

The assignment feature keeps every variable initialized before use and only
assigns expressions whose values are representable as C ``int``.  The
expression feature is independent of variables and only returns an int-ranged
expression.  New syntax features can be added as separate modules/strategies.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Union

from hypothesis import strategies as st

from .expressions import (
    Expr,
    VAR_SELECT_SLOTS,
    eval_expression,
    int_range_expression_strategy,
    render_expr,
)
from .types import INT_MAX, INT_MIN, UnsafeOperation


@dataclass(frozen=True)
class Decl:
    name: str
    init: Expr


@dataclass(frozen=True)
class Assign:
    name: str
    expr: Expr


@dataclass(frozen=True)
class Block:
    stmts: tuple["Stmt", ...]


Stmt = Union[Decl, Assign, Block]


@dataclass(frozen=True)
class Program:
    feature: str
    body: tuple[Stmt, ...]
    return_expr: Expr


def _current_env(scopes: list[dict[str, int]]) -> dict[str, int]:
    env: dict[str, int] = {}
    for scope in scopes:
        env.update(scope)
    return env


def _require_int(value: int) -> int:
    if not INT_MIN <= value <= INT_MAX:
        raise UnsafeOperation("value is outside C int range")
    return value


def _eval_stmt(stmt: Stmt, scopes: list[dict[str, int]]) -> None:
    if isinstance(stmt, Decl):
        if stmt.name in _current_env(scopes):
            raise ValueError(f"duplicate variable {stmt.name!r}")
        _, value = eval_expression(stmt.init, _current_env(scopes))
        scopes[-1][stmt.name] = _require_int(value)
        return

    if isinstance(stmt, Assign):
        for scope in reversed(scopes):
            if stmt.name in scope:
                _, value = eval_expression(stmt.expr, _current_env(scopes))
                scope[stmt.name] = _require_int(value)
                return
        raise ValueError(f"assignment to undefined variable {stmt.name!r}")

    if isinstance(stmt, Block):
        scopes.append({})
        try:
            for child in stmt.stmts:
                _eval_stmt(child, scopes)
        finally:
            scopes.pop()
        return

    raise TypeError(f"unknown statement node {type(stmt).__name__}")


def eval_program(program: Program) -> int:
    """Evaluate a generated program with the same C semantics used to build it."""
    if program.feature == "expression":
        if program.body:
            raise ValueError("expression feature must not have statements")
        _, value = eval_expression(program.return_expr, {})
        return _require_int(value)

    if program.feature != "assignment":
        raise ValueError(f"unknown feature {program.feature!r}")

    scopes: list[dict[str, int]] = [{}]
    for stmt in program.body:
        _eval_stmt(stmt, scopes)
    _, value = eval_expression(program.return_expr, _current_env(scopes))
    return _require_int(value)


def _render_stmt(stmt: Stmt, indent: str, lines: list[str]) -> None:
    if isinstance(stmt, Decl):
        lines.append(f"{indent}int {stmt.name} = {render_expr(stmt.init)};")
    elif isinstance(stmt, Assign):
        lines.append(f"{indent}{stmt.name} = {render_expr(stmt.expr)};")
    elif isinstance(stmt, Block):
        lines.append(f"{indent}{{")
        for child in stmt.stmts:
            _render_stmt(child, indent + "    ", lines)
        lines.append(f"{indent}}}")
    else:
        raise TypeError(f"unknown statement node {type(stmt).__name__}")


def render_program(program: Program) -> str:
    lines = ["int target(void) {"]
    for stmt in program.body:
        _render_stmt(stmt, "    ", lines)
    lines.append(f"    return {render_expr(program.return_expr)};")
    lines.append("}")
    return "\n".join(lines) + "\n"


@st.composite
def expression_program_strategy(
    draw: st.DrawFn,
    max_depth: int = 4,
) -> Program:
    expr = draw(int_range_expression_strategy({}, depth=max_depth))
    return Program(feature="expression", body=(), return_expr=expr)


@st.composite
def assignment_program_strategy(
    draw: st.DrawFn,
    max_depth: int = 4,
    max_variables: int = 3,
    max_statements: int = 3,
    max_block_depth: int = 2,
) -> Program:
    """Generate a straight-line program with a mandatory assignment.

    Variable names are assigned sequentially (`v0`, `v1`, ...).  References
    and assignment targets use a fixed integer draw range reduced modulo the
    currently visible names; this keeps every generated tree valid even while
    Hypothesis shrinks earlier statements or block-local declarations.
    """
    if max_variables < 1:
        raise ValueError("max_variables must be at least 1")

    scopes: list[dict[str, int]] = [{}]
    body: list[Stmt] = []
    counter = 0

    def visible_env() -> dict[str, int]:
        return _current_env(scopes)

    def next_name() -> str:
        nonlocal counter
        name = f"v{counter}"
        counter += 1
        return name

    def choose_expr(depth: int) -> Expr:
        return draw(int_range_expression_strategy(visible_env(), depth=depth))

    def value_of(expr: Expr) -> int:
        _, value = eval_expression(expr, visible_env())
        return _require_int(value)

    def assign_target(name: str, value: int) -> None:
        for scope in reversed(scopes):
            if name in scope:
                scope[name] = value
                return
        raise AssertionError(f"target {name!r} disappeared during generation")

    def choose_target() -> str:
        names = tuple(sorted(visible_env()))
        index = draw(st.integers(min_value=0, max_value=VAR_SELECT_SLOTS - 1))
        return names[index % len(names)]

    def generate_statement(nesting: int, out: list[Stmt]) -> None:
        kind = draw(st.integers(min_value=0, max_value=9))
        if kind < 3:
            name = next_name()
            init = choose_expr(max_depth)
            scopes[-1][name] = value_of(init)
            out.append(Decl(name, init))
            return

        if kind < 7 or nesting >= max_block_depth:
            target = choose_target()
            expr = choose_expr(max_depth)
            assign_target(target, value_of(expr))
            out.append(Assign(target, expr))
            return

        scopes.append({})
        inner: list[Stmt] = []
        try:
            inner_count = draw(st.integers(min_value=1, max_value=2))
            for _ in range(inner_count):
                generate_statement(nesting + 1, inner)
        finally:
            scopes.pop()
        out.append(Block(tuple(inner)))

    # Initial declarations are all initialized before any later statement.
    var_count = draw(st.integers(min_value=1, max_value=max_variables))
    for _ in range(var_count):
        name = next_name()
        init = choose_expr(max_depth)
        scopes[-1][name] = value_of(init)
        body.append(Decl(name, init))

    # Mandatory assignment so `--only assignment` always exercises assignment.
    target = choose_target()
    expr = choose_expr(max_depth)
    assign_target(target, value_of(expr))
    body.append(Assign(target, expr))

    if max_statements > 0:
        extra_count = draw(st.integers(min_value=1, max_value=max_statements))
        for _ in range(extra_count):
            generate_statement(0, body)

    return_expr = choose_expr(max_depth)
    return Program(
        feature="assignment",
        body=tuple(body),
        return_expr=return_expr,
    )
