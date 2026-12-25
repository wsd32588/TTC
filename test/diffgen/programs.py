"""Program AST, C-semantics evaluation, rendering, and shared generation state.

A Program may have function parameters and one or more driver argument sets.
Variables in the outer function scope include parameters; nested blocks push a
new scope so declarations may shadow an outer variable and restore it on exit.
The original expression/assignment strategies are kept unchanged; additional
features live in dependencies.py, scopes.py, and parameters.py.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Mapping, Sequence, Union

from hypothesis import strategies as st

from .expressions import (
    Expr,
    VAR_SELECT_SLOTS,
    eval_expression,
    int_range_expression_strategy,
    referenced_names,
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
class ChainAssign:
    """Right-associative ``a = b = expr;`` with distinct int targets."""

    targets: tuple[str, ...]
    expr: Expr


@dataclass(frozen=True)
class Block:
    stmts: tuple["Stmt", ...]


Stmt = Union[Decl, Assign, ChainAssign, Block]


@dataclass(frozen=True)
class Program:
    feature: str
    body: tuple[Stmt, ...]
    return_expr: Expr
    params: tuple[str, ...] = ()
    arg_sets: tuple[tuple[int, ...], ...] = ()


def _current_env(scopes: list[dict[str, int]]) -> dict[str, int]:
    env: dict[str, int] = {}
    for scope in scopes:
        env.update(scope)
    return env


def _require_int(value: int) -> int:
    if not INT_MIN <= value <= INT_MAX:
        raise UnsafeOperation("value is outside C int range")
    return value


def _find_scope(scopes: list[dict[str, int]], name: str) -> int:
    for index in range(len(scopes) - 1, -1, -1):
        if name in scopes[index]:
            return index
    raise ValueError(f"assignment to undefined variable {name!r}")


def _eval_stmt(
    stmt: Stmt,
    scopes: list[dict[str, int]],
    *,
    skip_assignments: bool = False,
) -> None:
    if isinstance(stmt, Decl):
        if stmt.name in scopes[-1]:
            raise ValueError(f"duplicate variable {stmt.name!r} in one scope")
        if stmt.name in referenced_names(stmt.init):
            raise ValueError(
                f"initializer of {stmt.name!r} reads the variable being declared")
        _, value = eval_expression(stmt.init, _current_env(scopes))
        scopes[-1][stmt.name] = _require_int(value)
        return

    if isinstance(stmt, Assign):
        if skip_assignments:
            return
        scope_index = _find_scope(scopes, stmt.name)
        _, value = eval_expression(stmt.expr, _current_env(scopes))
        scopes[scope_index][stmt.name] = _require_int(value)
        return

    if isinstance(stmt, ChainAssign):
        if skip_assignments:
            return
        if len(stmt.targets) < 2 or len(set(stmt.targets)) != len(stmt.targets):
            raise ValueError("chain assignment needs at least two distinct targets")
        target_scopes = [(name, _find_scope(scopes, name)) for name in stmt.targets]
        _, value = eval_expression(stmt.expr, _current_env(scopes))
        value = _require_int(value)
        for name, scope_index in target_scopes:
            scopes[scope_index][name] = value
        return

    if isinstance(stmt, Block):
        scopes.append({})
        try:
            for child in stmt.stmts:
                _eval_stmt(child, scopes, skip_assignments=skip_assignments)
        finally:
            scopes.pop()
        return

    raise TypeError(f"unknown statement node {type(stmt).__name__}")


def program_arg_sets(program: Program) -> tuple[tuple[int, ...], ...]:
    if program.params:
        if not program.arg_sets:
            raise ValueError("parameterized program has no argument sets")
        for args in program.arg_sets:
            if len(args) != len(program.params):
                raise ValueError("argument count does not match parameter count")
            for value in args:
                _require_int(value)
        return program.arg_sets
    if program.arg_sets:
        raise ValueError("argument sets require parameters")
    return ((),)


def _eval_program_for_args(
    program: Program,
    args: tuple[int, ...],
    *,
    skip_assignments: bool,
) -> int:
    if len(args) != len(program.params):
        raise ValueError("argument count does not match parameter count")
    if len(set(program.params)) != len(program.params):
        raise ValueError("duplicate parameter names")
    for value in args:
        _require_int(value)
    scopes: list[dict[str, int]] = [{}]
    if program.params:
        scopes[0].update(zip(program.params, args))
    for stmt in program.body:
        _eval_stmt(stmt, scopes, skip_assignments=skip_assignments)
    _, value = eval_expression(program.return_expr, _current_env(scopes))
    return _require_int(value)


def eval_program_values(
    program: Program,
    *,
    skip_assignments: bool = False,
) -> tuple[int, ...]:
    """Evaluate for every driver argument set, in driver output order."""
    return tuple(
        _eval_program_for_args(
            program, args, skip_assignments=skip_assignments)
        for args in program_arg_sets(program)
    )


def eval_program(program: Program, args: Sequence[int] | None = None) -> int:
    """Compatibility helper for single-output programs (or explicit args)."""
    if args is not None:
        return _eval_program_for_args(
            program, tuple(args), skip_assignments=False)
    values = eval_program_values(program)
    if len(values) != 1:
        raise ValueError(
            "program has multiple argument sets; use eval_program_values()")
    return values[0]


def program_has_assignments(program: Program) -> bool:
    def check(stmt: Stmt) -> bool:
        if isinstance(stmt, (Assign, ChainAssign)):
            return True
        if isinstance(stmt, Block):
            return any(check(child) for child in stmt.stmts)
        return False

    return any(check(stmt) for stmt in program.body)


def _render_stmt(stmt: Stmt, indent: str, lines: list[str]) -> None:
    if isinstance(stmt, Decl):
        lines.append(f"{indent}int {stmt.name} = {render_expr(stmt.init)};")
    elif isinstance(stmt, Assign):
        lines.append(f"{indent}{stmt.name} = {render_expr(stmt.expr)};")
    elif isinstance(stmt, ChainAssign):
        targets = " = ".join(stmt.targets)
        lines.append(f"{indent}{targets} = {render_expr(stmt.expr)};")
    elif isinstance(stmt, Block):
        lines.append(f"{indent}{{")
        for child in stmt.stmts:
            _render_stmt(child, indent + "    ", lines)
        lines.append(f"{indent}}}")
    else:
        raise TypeError(f"unknown statement node {type(stmt).__name__}")


def render_program(program: Program, name: str = "target") -> str:
    if program.params:
        signature = ", ".join(f"int {param}" for param in program.params)
    else:
        signature = "void"
    lines = [f"int {name}({signature}) {{"]
    for stmt in program.body:
        _render_stmt(stmt, "    ", lines)
    lines.append(f"    return {render_expr(program.return_expr)};")
    lines.append("}")
    return "\n".join(lines) + "\n"


class GenerationWorlds:
    """Scope stack for one or more argument-set worlds.

    All worlds have the same variable names and scope structure; only their
    values differ.  This lets generators prove every operation is safe for
    all driver argument values at once.
    """

    def __init__(self, initial_envs: Sequence[Mapping[str, int]] = ()) -> None:
        envs = tuple(initial_envs)
        if not envs:
            envs = ({},)
        self.scopes: list[list[dict[str, int]]] = [
            [dict(env)] for env in envs
        ]

    @property
    def world_count(self) -> int:
        return len(self.scopes)

    def visible_envs(self) -> tuple[dict[str, int], ...]:
        return tuple(_current_env(scopes) for scopes in self.scopes)

    def visible_envs_excluding(self, name: str) -> tuple[dict[str, int], ...]:
        result = []
        for env in self.visible_envs():
            copied = dict(env)
            copied.pop(name, None)
            result.append(copied)
        return tuple(result)

    def visible_names(self) -> tuple[str, ...]:
        return tuple(sorted(self.visible_envs()[0]))

    def push_scope(self) -> None:
        for scopes in self.scopes:
            scopes.append({})

    def pop_scope(self) -> None:
        if len(self.scopes[0]) <= 1:
            raise ValueError("cannot pop the function scope")
        for scopes in self.scopes:
            scopes.pop()

    def eval_values(
        self,
        expr: Expr,
        envs: Sequence[Mapping[str, int]] | None = None,
    ) -> list[int]:
        use_envs = self.visible_envs() if envs is None else tuple(envs)
        values: list[int] = []
        for env in use_envs:
            _, value = eval_expression(expr, env)
            values.append(_require_int(value))
        return values

    def _check_declare(self, name: str, allow_shadow: bool) -> None:
        if name in self.scopes[0][-1]:
            raise ValueError(f"duplicate variable {name!r} in one scope")
        if not allow_shadow and any(
            name in scope for scopes in self.scopes for scope in scopes
        ):
            raise ValueError(f"variable {name!r} would shadow an outer variable")

    def declare_values(
        self,
        name: str,
        values: Sequence[int],
        *,
        allow_shadow: bool = False,
    ) -> None:
        self._check_declare(name, allow_shadow)
        if len(values) != self.world_count:
            raise ValueError("value count does not match world count")
        checked = [_require_int(value) for value in values]
        for world, scopes in enumerate(self.scopes):
            scopes[-1][name] = checked[world]

    def declare(
        self,
        name: str,
        init: Expr,
        *,
        allow_shadow: bool = False,
        exclude_name: bool = False,
    ) -> list[int]:
        envs = (
            self.visible_envs_excluding(name)
            if exclude_name
            else self.visible_envs()
        )
        values = self.eval_values(init, envs)
        self.declare_values(name, values, allow_shadow=allow_shadow)
        return values

    def _find_scope_index(self, name: str) -> int:
        for index in range(len(self.scopes[0]) - 1, -1, -1):
            if name in self.scopes[0][index]:
                return index
        raise ValueError(f"assignment to undefined variable {name!r}")

    def assign_values(self, name: str, values: Sequence[int]) -> None:
        if len(values) != self.world_count:
            raise ValueError("value count does not match world count")
        checked = [_require_int(value) for value in values]
        scope_index = self._find_scope_index(name)
        for world, scopes in enumerate(self.scopes):
            if name not in scopes[scope_index]:
                raise ValueError(f"variable {name!r} missing in scope")
            scopes[scope_index][name] = checked[world]

    def assign(self, name: str, expr: Expr) -> list[int]:
        values = self.eval_values(expr)
        self.assign_values(name, values)
        return values

    def chain_assign(self, names: Sequence[str], expr: Expr) -> list[int]:
        if len(names) < 2 or len(set(names)) != len(names):
            raise ValueError("chain assignment needs at least two distinct targets")
        for name in names:
            self._find_scope_index(name)
        values = self.eval_values(expr)
        for name in names:
            self.assign_values(name, values)
        return values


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
    """Original random assignment mode, kept as a baseline/control."""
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

    var_count = draw(st.integers(min_value=1, max_value=max_variables))
    for _ in range(var_count):
        name = next_name()
        init = choose_expr(max_depth)
        scopes[-1][name] = value_of(init)
        body.append(Decl(name, init))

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
