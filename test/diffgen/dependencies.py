"""Data-dependency oriented assignment programs.

Every generated program contains:
* a declaration dependency chain (v1 reads v0, etc. when possible),
* a self-update (``v = f(v, ...)`` where the value changes),
* a chained assignment (``a = b = expr;``) when at least two variables exist,
* a cross-variable assignment,
* a return of a variable whose final value differs from its initial value,
  so deleting all assignments is guaranteed to change the return value.
"""

from __future__ import annotations

from hypothesis import strategies as st

from .expressions import (
    VAR_SELECT_SLOTS,
    VarRef,
    int_const_expression,
    int_expression_with_reference_strategy,
    int_range_expression_strategy,
)
from .programs import (
    Assign,
    ChainAssign,
    Decl,
    GenerationWorlds,
    Program,
)
from .types import INT_MAX, INT_MIN


def _choose_name(draw: st.DrawFn, names: tuple[str, ...], offset: int = 0) -> str:
    index = draw(st.integers(min_value=0, max_value=VAR_SELECT_SLOTS - 1))
    return names[(index + offset) % len(names)]


def _distinct_pair(draw: st.DrawFn, names: tuple[str, ...]) -> tuple[str, str]:
    if len(names) < 2:
        raise ValueError("need at least two visible variables")
    first = _choose_name(draw, names)
    second_index = draw(st.integers(min_value=1, max_value=len(names) - 1))
    return first, names[(names.index(first) + second_index) % len(names)]


@st.composite
def dependency_program_strategy(
    draw: st.DrawFn,
    max_depth: int = 4,
    max_variables: int = 3,
    max_statements: int = 3,
    max_block_depth: int = 2,
) -> Program:
    del max_block_depth
    if max_variables < 1:
        raise ValueError("max_variables must be at least 1")

    gw = GenerationWorlds(({},))
    body: list[Decl | Assign | ChainAssign] = []
    initial_values: dict[str, int] = {}

    min_vars = 2 if max_variables >= 2 else 1
    var_count = draw(st.integers(min_value=min_vars, max_value=max_variables))

    # Initial declarations; v1 is always derived from v0 to start a chain.
    for index in range(var_count):
        name = f"v{index}"
        visible = tuple(sorted(gw.visible_names()))
        if index == 1 or (
            index > 1 and draw(st.integers(min_value=0, max_value=1)) == 0
        ):
            source = visible[0] if index == 1 else _choose_name(draw, visible)
            init = draw(int_expression_with_reference_strategy(
                gw.visible_envs(), source, max_depth))
        else:
            init = draw(int_range_expression_strategy(
                envs=gw.visible_envs(), depth=max_depth))
        values = gw.declare(name, init, exclude_name=True)
        initial_values[name] = values[0]
        body.append(Decl(name, init))

    names = tuple(sorted(gw.visible_names()))

    # Forced self-update: the expression must read the target and change it.
    self_target = _choose_name(draw, names)
    old_values = gw.eval_values(VarRef(self_target))
    self_expr = draw(int_expression_with_reference_strategy(
        gw.visible_envs(), self_target, max_depth,
        require_change_from=old_values))
    gw.assign(self_target, self_expr)
    body.append(Assign(self_target, self_expr))

    # Forced cross-variable dependency when two or more variables are visible.
    if len(names) >= 2:
        target, source = _distinct_pair(draw, names)
        cross_expr = draw(int_expression_with_reference_strategy(
            gw.visible_envs(), source, max_depth))
        gw.assign(target, cross_expr)
        body.append(Assign(target, cross_expr))

        # Forced chained assignment, whose RHS also reads a variable.
        chain_targets = _distinct_pair(draw, tuple(sorted(gw.visible_names())))
        chain_source = _choose_name(draw, tuple(sorted(gw.visible_names())))
        chain_expr = draw(int_expression_with_reference_strategy(
            gw.visible_envs(), chain_source, max_depth))
        gw.chain_assign(chain_targets, chain_expr)
        body.append(ChainAssign(chain_targets, chain_expr))

    # Optional extra assignments; declarations stay at the front so deleting
    # all assignments cannot make an initializer unsafe.
    if max_statements > 0:
        extra_count = draw(st.integers(min_value=0, max_value=max_statements))
        for _ in range(extra_count):
            current = tuple(sorted(gw.visible_names()))
            kind = draw(st.integers(min_value=0, max_value=2))
            if kind == 0 and len(current) >= 2:
                targets = _distinct_pair(draw, current)
                source = _choose_name(draw, current)
                expr = draw(int_expression_with_reference_strategy(
                    gw.visible_envs(), source, max_depth))
                gw.chain_assign(targets, expr)
                body.append(ChainAssign(targets, expr))
            elif kind == 1:
                target = _choose_name(draw, current)
                old = gw.eval_values(VarRef(target))
                expr = draw(int_expression_with_reference_strategy(
                    gw.visible_envs(), target, max_depth,
                    require_change_from=old))
                gw.assign(target, expr)
                body.append(Assign(target, expr))
            else:
                target = _choose_name(draw, current)
                source = _choose_name(draw, current)
                expr = draw(int_expression_with_reference_strategy(
                    gw.visible_envs(), source, max_depth))
                gw.assign(target, expr)
                body.append(Assign(target, expr))

    sink = _choose_name(draw, tuple(sorted(gw.visible_names())))
    final_value = gw.eval_values(VarRef(sink))[0]
    initial_value = initial_values[sink]
    if final_value == initial_value:
        if initial_value == INT_MAX:
            new_value = INT_MAX - 1
        elif initial_value == INT_MIN:
            new_value = INT_MIN + 1
        else:
            new_value = initial_value + 1
        const_expr = int_const_expression(new_value)
        gw.assign(sink, const_expr)
        body.append(Assign(sink, const_expr))

    return Program(
        feature="dependency",
        body=tuple(body),
        return_expr=VarRef(sink),
    )
