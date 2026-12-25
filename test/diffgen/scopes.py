"""Nested-scope variable shadowing programs.

The generated shape makes both restoration levels observable:

    int v0 = A; int v1 = B;
    {
        int v0 = ...;      // shadows outer v0
        v0 = D;            // D != A
        if depth >= 2:
            { int v0 = ...; v0 = F; }   // F != D
            v1 = v0;       // must restore inner v0 (D), not leak F
        else:
            v1 = v0;       // capture inner value D
    }
    return v0 (+/-) v1;    // outer v0 must restore A; v1 carries D

Every program has at least one shadowing declaration and a nested block;
when --max-block-depth >= 2 and two outer variables exist, a second level is
generated as well.
"""

from __future__ import annotations

from hypothesis import strategies as st

from .expressions import (
    VAR_SELECT_SLOTS,
    Binary,
    VarRef,
    int_const_expression,
    int_expression_with_reference_strategy,
    int_range_expression_strategy,
)
from .programs import (
    Assign,
    Block,
    Decl,
    GenerationWorlds,
    Program,
)
from .types import I32, INT_MAX, INT_MIN, UnsafeOperation, binary_op


def _choose_name(draw: st.DrawFn, names: tuple[str, ...]) -> str:
    index = draw(st.integers(min_value=0, max_value=VAR_SELECT_SLOTS - 1))
    return names[index % len(names)]


def _distinct_const(value: int) -> int:
    if value == INT_MAX:
        return INT_MAX - 1
    if value == INT_MIN:
        return INT_MIN + 1
    return value + 1


def _safe_binary_return(gw: GenerationWorlds, first: str, second: str):
    for op in ("+", "-", "*"):
        try:
            for world_env in gw.visible_envs():
                binary_op(op, I32, world_env[first], I32, world_env[second])
        except UnsafeOperation:
            continue
        return Binary(op, VarRef(first), VarRef(second))
    return VarRef(first)


@st.composite
def scope_program_strategy(
    draw: st.DrawFn,
    max_depth: int = 4,
    max_variables: int = 3,
    max_statements: int = 3,
    max_block_depth: int = 2,
) -> Program:
    del max_statements
    effective_block_depth = max(1, max_block_depth)
    if max_variables < 1:
        raise ValueError("max_variables must be at least 1")

    gw = GenerationWorlds(({},))
    body: list[Decl | Assign | Block] = []

    outer_min = 2 if max_variables >= 2 else 1
    outer_count = draw(st.integers(min_value=outer_min, max_value=max_variables))
    for index in range(outer_count):
        name = f"v{index}"
        if index == 0:
            expr = draw(int_range_expression_strategy(
                envs=gw.visible_envs(), depth=max_depth))
        elif draw(st.integers(min_value=0, max_value=1)) == 0:
            source = _choose_name(draw, tuple(sorted(gw.visible_names())))
            expr = draw(int_expression_with_reference_strategy(
                gw.visible_envs(), source, max_depth))
        else:
            expr = draw(int_range_expression_strategy(
                envs=gw.visible_envs(), depth=max_depth))
        gw.declare(name, expr, exclude_name=True)
        body.append(Decl(name, expr))

    all_names = tuple(sorted(gw.visible_names()))
    target = _choose_name(draw, all_names)
    candidates = tuple(name for name in all_names if name != target)
    other = _choose_name(draw, candidates) if candidates else None
    outer_target_value = gw.eval_values(VarRef(target))[0]

    gw.push_scope()
    inner_body: list[Decl | Assign | Block] = []

    # Inner declaration shadows outer target and never reads itself.
    inner_envs = gw.visible_envs_excluding(target)
    if other is not None:
        inner_init = draw(int_expression_with_reference_strategy(
            inner_envs, other, max_depth))
    else:
        inner_init = draw(int_range_expression_strategy(
            envs=inner_envs, depth=max_depth))
    gw.declare(target, inner_init, allow_shadow=True, exclude_name=True)
    inner_body.append(Decl(target, inner_init))

    # A self-update inside the shadow scope, forced to change its value.
    old = gw.eval_values(VarRef(target))
    inner_expr = draw(int_expression_with_reference_strategy(
        gw.visible_envs(), target, max_depth, require_change_from=old))
    gw.assign(target, inner_expr)
    inner_body.append(Assign(target, inner_expr))

    # Make the shadow value distinct from the outer value so that a failure
    # to restore the outer variable is visible in the final result.
    if gw.eval_values(VarRef(target))[0] == outer_target_value:
        const_expr = int_const_expression(_distinct_const(outer_target_value))
        gw.assign(target, const_expr)
        inner_body.append(Assign(target, const_expr))

    if effective_block_depth >= 2 and other is not None:
        inner_value = gw.eval_values(VarRef(target))[0]
        gw.push_scope()
        nested_body: list[Decl | Assign] = []
        nested_envs = gw.visible_envs_excluding(target)
        nested_init = draw(int_expression_with_reference_strategy(
            nested_envs, other, max_depth))
        gw.declare(target, nested_init, allow_shadow=True, exclude_name=True)
        nested_body.append(Decl(target, nested_init))

        # Assign a nested value distinct from the value that must be restored.
        nested_expr = int_const_expression(_distinct_const(inner_value))
        gw.assign(target, nested_expr)
        nested_body.append(Assign(target, nested_expr))

        gw.pop_scope()
        inner_body.append(Block(tuple(nested_body)))
        # Capture restored inner value into the non-shadowed outer variable.
        capture = Assign(other, VarRef(target))
        gw.assign(other, capture.expr)
        inner_body.append(capture)
    elif other is not None:
        capture = Assign(other, VarRef(target))
        gw.assign(other, capture.expr)
        inner_body.append(capture)

    gw.pop_scope()
    body.append(Block(tuple(inner_body)))

    if other is not None:
        return_expr = _safe_binary_return(gw, target, other)
    else:
        return_expr = VarRef(target)

    return Program(
        feature="scope",
        body=tuple(body),
        return_expr=return_expr,
    )
