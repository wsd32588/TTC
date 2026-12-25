"""int function-parameter programs with 1..6 parameters.

Each generated function reads every parameter through a local declaration.
The unified GCC driver calls the function with several fixed argument vectors
(including 0, 1, -1, small mixed values, and INT_MAX/INT_MIN boundaries);
the generator checks every operation against all argument values at once.
"""

from __future__ import annotations

from hypothesis import strategies as st

from .expressions import (
    VAR_SELECT_SLOTS,
    VarRef,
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


def arg_sets_for_arity(arity: int) -> tuple[tuple[int, ...], ...]:
    if not 1 <= arity <= 6:
        raise ValueError("parameter arity must be between 1 and 6")
    mixed = (7, -3, 5, -7, 3, -5)
    patterns = (
        tuple(0 for _ in range(arity)),
        tuple(1 for _ in range(arity)),
        tuple(-1 for _ in range(arity)),
        tuple(mixed[i] for i in range(arity)),
        tuple(INT_MAX if i % 2 == 0 else 0 for i in range(arity)),
        tuple(INT_MIN if i == 0 else (-1 if i == 1 else 2) for i in range(arity)),
    )
    # Keep order stable and remove accidental duplicates for small arities.
    unique: list[tuple[int, ...]] = []
    for pattern in patterns:
        if pattern not in unique:
            unique.append(pattern)
    return tuple(unique)


def _choose_name(draw: st.DrawFn, names: tuple[str, ...]) -> str:
    index = draw(st.integers(min_value=0, max_value=VAR_SELECT_SLOTS - 1))
    return names[index % len(names)]


def _distinct_pair(draw: st.DrawFn, names: tuple[str, ...]) -> tuple[str, str]:
    first = _choose_name(draw, names)
    offset = draw(st.integers(min_value=1, max_value=len(names) - 1))
    return first, names[(names.index(first) + offset) % len(names)]


@st.composite
def params_program_strategy(
    draw: st.DrawFn,
    max_depth: int = 4,
    max_variables: int = 3,
    max_statements: int = 3,
    max_block_depth: int = 2,
) -> Program:
    del max_block_depth
    if max_variables < 1:
        raise ValueError("max_variables must be at least 1")

    arity = draw(st.integers(min_value=1, max_value=6))
    params = tuple(f"p{index}" for index in range(arity))
    arg_sets = arg_sets_for_arity(arity)
    initial_envs = tuple(
        {params[index]: args[index] for index in range(arity)}
        for args in arg_sets
    )
    gw = GenerationWorlds(initial_envs)
    body: list[Decl | Assign | ChainAssign] = []

    # At least one local per parameter so every parameter register is read.
    local_count = max(arity, max_variables)
    for index in range(local_count):
        name = f"v{index}"
        envs = gw.visible_envs()
        if index < arity:
            init = draw(int_expression_with_reference_strategy(
                envs, params[index], max_depth))
        else:
            init = draw(int_range_expression_strategy(
                envs=envs, depth=max_depth))
        gw.declare(name, init, exclude_name=True)
        body.append(Decl(name, init))

    local_names = tuple(f"v{index}" for index in range(local_count))
    names = tuple(sorted(gw.visible_names()))
    target = _choose_name(draw, local_names)
    source = _choose_name(draw, names)
    expr = draw(int_expression_with_reference_strategy(
        gw.visible_envs(), source, max_depth))
    gw.assign(target, expr)
    body.append(Assign(target, expr))

    if max_statements > 0:
        extra_count = draw(st.integers(min_value=0, max_value=max_statements))
        for _ in range(extra_count):
            current = tuple(sorted(gw.visible_names()))
            kind = draw(st.integers(min_value=0, max_value=2))
            if kind == 0 and len(local_names) >= 2:
                targets = _distinct_pair(draw, local_names)
                source = _choose_name(draw, current)
                expr = draw(int_expression_with_reference_strategy(
                    gw.visible_envs(), source, max_depth))
                gw.chain_assign(targets, expr)
                body.append(ChainAssign(targets, expr))
            elif kind == 1:
                target = _choose_name(draw, local_names)
                old = gw.eval_values(VarRef(target))
                expr = draw(int_expression_with_reference_strategy(
                    gw.visible_envs(), target, max_depth,
                    require_change_from=old))
                gw.assign(target, expr)
                body.append(Assign(target, expr))
            else:
                target = _choose_name(draw, local_names)
                source = _choose_name(draw, current)
                expr = draw(int_expression_with_reference_strategy(
                    gw.visible_envs(), source, max_depth))
                gw.assign(target, expr)
                body.append(Assign(target, expr))

    required_param = _choose_name(draw, params)
    return_expr = draw(int_expression_with_reference_strategy(
        gw.visible_envs(), required_param, max_depth))
    values = gw.eval_values(return_expr)
    if len(set(values)) <= 1:
        # p0 takes several distinct values across arg_sets_for_arity().
        return_expr = VarRef("p0")

    return Program(
        feature="params",
        body=tuple(body),
        return_expr=return_expr,
        params=params,
        arg_sets=arg_sets,
    )
