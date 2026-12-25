"""Coverage, dependency sensitivity, and timing statistics for differential runs.

The report deliberately separates:

* source_coverage: how many distinct test-function sources actually ran;
* syntax_features: AST-derived feature counts (operators, depths, variables,
  scopes, shadowing, boundary literals);
* semantic_dependency: whether return values really change when assignments
  are removed or driver arguments are varied;
* timings: compile/link/run seconds counted per backend and stage.

Canonical source hashing renders each function with the symbol name ``target``
and no batch suffix, so source uniqueness is independent of batch numbering.
"""

from __future__ import annotations

import hashlib
from collections import Counter
from typing import Any

from .expressions import (
    Binary,
    Expr,
    Literal,
    Paren,
    Unary,
    VarRef,
    expression_depth,
    literal_type,
    referenced_names,
)
from .programs import (
    Assign,
    Block,
    ChainAssign,
    Decl,
    Program,
    Stmt,
    eval_program_values,
    program_has_assignments,
    render_program,
)
from .types import INT_MAX, UnsafeOperation

BOUNDARY_LITERAL_VALUES = frozenset((
    0, 1, INT_MAX, 1 << 31, (1 << 32) - 1, 1 << 32,
    (1 << 63) - 1, 1 << 63, (1 << 64) - 1,
))


def _sha256(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def _expr_walk(
    expr: Expr,
    params: frozenset[str],
    features: dict[str, Any],
    *,
    root: bool,
) -> None:
    if root:
        features["expression_depth_histogram"][expression_depth(expr)] += 1

    if isinstance(expr, Literal):
        features["literal_count"] += 1
        features["literal_suffixes"][expr.suffix] += 1
        try:
            features["literal_types"][literal_type(expr.value, expr.suffix).name] += 1
        except Exception:  # noqa: BLE001 - generator should never hit this
            features["literal_types"]["invalid"] += 1
        if expr.value in BOUNDARY_LITERAL_VALUES:
            features["boundary_literals"] += 1
        return

    if isinstance(expr, VarRef):
        features["variable_reads"] += 1
        if expr.name in params:
            features["parameter_reads"] += 1
        return

    if isinstance(expr, Unary):
        features["unary_ops"][expr.op] += 1
        _expr_walk(expr.operand, params, features, root=False)
        return

    if isinstance(expr, Binary):
        features["binary_ops"][expr.op] += 1
        _expr_walk(expr.lhs, params, features, root=False)
        _expr_walk(expr.rhs, params, features, root=False)
        return

    if isinstance(expr, Paren):
        _expr_walk(expr.inner, params, features, root=False)
        return

    raise TypeError(f"unknown expression node {type(expr).__name__}")


def _syntax_features(program: Program) -> dict[str, Any]:
    params = frozenset(program.params)
    features: dict[str, Any] = {
        "unary_ops": Counter(),
        "binary_ops": Counter(),
        "expression_depth_histogram": Counter(),
        "literal_suffixes": Counter(),
        "literal_types": Counter(),
        "literal_count": 0,
        "boundary_literals": 0,
        "expression_roots": 0,
        "variable_declarations": 0,
        "assignment_statements": 0,
        "assignment_targets": 0,
        "variable_reads": 0,
        "parameter_reads": 0,
        "chain_assignments": 0,
        "self_updates": 0,
        "assignments_referencing_variables": 0,
        "declarations_referencing_variables": 0,
        "blocks": 0,
        "shadowing_declarations": 0,
        "returns_referencing_variables": 0,
        "returns_referencing_parameters": 0,
    }
    scopes: list[set[str]] = [set(params)]
    max_expr_depth = 0

    def visit_expr(expr: Expr, *, root: bool) -> None:
        nonlocal max_expr_depth
        if root:
            features["expression_roots"] += 1
            max_expr_depth = max(max_expr_depth, expression_depth(expr))
        _expr_walk(expr, params, features, root=root)

    def visit_stmt(stmt: Stmt, block_depth: int) -> None:
        if isinstance(stmt, Decl):
            features["variable_declarations"] += 1
            if stmt.name in scopes[-1]:
                raise ValueError(f"duplicate variable {stmt.name!r}")
            if any(stmt.name in scope for scope in scopes[:-1]):
                features["shadowing_declarations"] += 1
            refs = referenced_names(stmt.init)
            if refs:
                features["declarations_referencing_variables"] += 1
            visit_expr(stmt.init, root=True)
            scopes[-1].add(stmt.name)
            return

        if isinstance(stmt, Assign):
            refs = referenced_names(stmt.expr)
            features["assignment_statements"] += 1
            features["assignment_targets"] += 1
            if refs:
                features["assignments_referencing_variables"] += 1
            if stmt.name in refs:
                features["self_updates"] += 1
            visit_expr(stmt.expr, root=True)
            return

        if isinstance(stmt, ChainAssign):
            refs = referenced_names(stmt.expr)
            features["assignment_statements"] += 1
            features["assignment_targets"] += len(stmt.targets)
            features["chain_assignments"] += 1
            if refs:
                features["assignments_referencing_variables"] += 1
            if any(target in refs for target in stmt.targets):
                features["self_updates"] += 1
            visit_expr(stmt.expr, root=True)
            return

        if isinstance(stmt, Block):
            features["blocks"] += 1
            scopes.append(set())
            try:
                for child in stmt.stmts:
                    visit_stmt(child, block_depth + 1)
            finally:
                scopes.pop()
            return

        raise TypeError(f"unknown statement node {type(stmt).__name__}")

    for stmt in program.body:
        visit_stmt(stmt, 0)
    visit_expr(program.return_expr, root=True)
    if referenced_names(program.return_expr):
        features["returns_referencing_variables"] = 1
        if referenced_names(program.return_expr) & params:
            features["returns_referencing_parameters"] = 1

    features["max_expression_depth"] = max_expr_depth
    # Track block nesting depth separately from expression depth.
    max_block_depth = 0

    def block_depth(stmt: Stmt, current: int) -> None:
        nonlocal max_block_depth
        if isinstance(stmt, Block):
            max_block_depth = max(max_block_depth, current + 1)
            for child in stmt.stmts:
                block_depth(child, current + 1)
        else:
            if isinstance(stmt, (Decl,)):
                return

    for stmt in program.body:
        block_depth(stmt, 0)
    features["max_nested_scope_depth"] = max_block_depth
    return features


class CoverageAccumulator:
    def __init__(self, feature: str) -> None:
        self.feature = feature
        self.executed_cases = 0
        self.passed_cases = 0
        self.batches = 0
        self.source_counts: Counter[str] = Counter()

        self.unary_ops: Counter[str] = Counter()
        self.binary_ops: Counter[str] = Counter()
        self.expression_depth_histogram: Counter[int] = Counter()
        self.max_expression_depth_histogram: Counter[int] = Counter()
        self.nested_scope_depth_histogram: Counter[int] = Counter()
        self.literal_suffixes: Counter[str] = Counter()
        self.literal_types: Counter[str] = Counter()
        self.parameter_arity_histogram: Counter[int] = Counter()

        self.literal_count = 0
        self.boundary_literals = 0
        self.expression_roots = 0
        self.variable_declarations = 0
        self.assignment_statements = 0
        self.assignment_targets = 0
        self.variable_reads = 0
        self.parameter_reads = 0
        self.chain_assignments = 0
        self.self_updates = 0
        self.assignments_referencing_variables = 0
        self.declarations_referencing_variables = 0
        self.blocks = 0
        self.shadowing_declarations = 0
        self.programs_with_shadowing = 0
        self.max_nested_scope_depth = 0

        self.returns_referencing_variables = 0
        self.returns_referencing_parameters = 0
        self.parameterized_cases = 0
        self.param_changed_across_arg_sets = 0
        self.param_unchanged_across_arg_sets = 0
        self.cases_with_assignments = 0
        self.cases_without_assignments = 0
        self.changed_when_assignments_removed = 0
        self.unchanged_when_assignments_removed = 0
        self.unsafe_when_assignments_removed = 0
        self.semantic_dependency_cases = 0

        self.timings: dict[str, dict[str, dict[str, float | int]]] = {}

    def record_batch(self) -> None:
        self.batches += 1

    def add_timings(self, timings: dict[str, dict[str, Any]]) -> None:
        for backend, stages in timings.items():
            for stage, value in stages.items():
                if isinstance(value, dict):
                    seconds = float(value.get("seconds", 0.0))
                    calls = int(value.get("calls", 1))
                else:
                    seconds = float(value)
                    calls = 1
                bucket = self.timings.setdefault(backend, {}).setdefault(
                    stage, {"seconds": 0.0, "calls": 0})
                bucket["seconds"] += seconds
                bucket["calls"] += calls

    def record(
        self,
        program: Program,
        expected_values: tuple[int, ...],
        *,
        passed: bool,
    ) -> None:
        self.executed_cases += 1
        if passed:
            self.passed_cases += 1
        source = render_program(program)
        self.source_counts[_sha256(source)] += 1

        features = _syntax_features(program)
        self.unary_ops.update(features["unary_ops"])
        self.binary_ops.update(features["binary_ops"])
        self.expression_depth_histogram.update(
            features["expression_depth_histogram"])
        self.literal_suffixes.update(features["literal_suffixes"])
        self.literal_types.update(features["literal_types"])
        for key in (
            "literal_count",
            "boundary_literals",
            "expression_roots",
            "variable_declarations",
            "assignment_statements",
            "assignment_targets",
            "variable_reads",
            "parameter_reads",
            "chain_assignments",
            "self_updates",
            "assignments_referencing_variables",
            "declarations_referencing_variables",
            "blocks",
            "shadowing_declarations",
        ):
            setattr(self, key, getattr(self, key) + int(features[key]))

        self.max_expression_depth_histogram[features["max_expression_depth"]] += 1
        self.nested_scope_depth_histogram[features["max_nested_scope_depth"]] += 1
        self.max_nested_scope_depth = max(
            self.max_nested_scope_depth, features["max_nested_scope_depth"])
        if features["shadowing_declarations"]:
            self.programs_with_shadowing += 1

        self.returns_referencing_variables += int(
            features["returns_referencing_variables"])
        self.returns_referencing_parameters += int(
            features["returns_referencing_parameters"])

        if program.params:
            self.parameterized_cases += 1
            self.parameter_arity_histogram[len(program.params)] += 1
            if len(set(expected_values)) > 1:
                self.param_changed_across_arg_sets += 1
            else:
                self.param_unchanged_across_arg_sets += 1

        assignment_sensitive = False
        if program_has_assignments(program):
            self.cases_with_assignments += 1
            try:
                removed = eval_program_values(program, skip_assignments=True)
            except (UnsafeOperation, ValueError):
                self.unsafe_when_assignments_removed += 1
            else:
                if removed != expected_values:
                    self.changed_when_assignments_removed += 1
                    assignment_sensitive = True
                else:
                    self.unchanged_when_assignments_removed += 1
        else:
            self.cases_without_assignments += 1

        param_sensitive = bool(
            program.params and len(set(expected_values)) > 1)
        if assignment_sensitive or param_sensitive:
            self.semantic_dependency_cases += 1

    def merge(self, other: "CoverageAccumulator") -> None:
        self.executed_cases += other.executed_cases
        self.passed_cases += other.passed_cases
        self.batches += other.batches
        self.source_counts.update(other.source_counts)
        for name in (
            "literal_count", "boundary_literals", "expression_roots",
            "variable_declarations", "assignment_statements", "assignment_targets",
            "variable_reads", "parameter_reads", "chain_assignments",
            "self_updates", "assignments_referencing_variables",
            "declarations_referencing_variables", "blocks",
            "shadowing_declarations", "programs_with_shadowing",
            "returns_referencing_variables", "returns_referencing_parameters",
            "parameterized_cases", "param_changed_across_arg_sets",
            "param_unchanged_across_arg_sets", "cases_with_assignments",
            "cases_without_assignments", "changed_when_assignments_removed",
            "unchanged_when_assignments_removed",
            "unsafe_when_assignments_removed", "semantic_dependency_cases",
        ):
            setattr(self, name, getattr(self, name) + getattr(other, name))
        self.unary_ops.update(other.unary_ops)
        self.binary_ops.update(other.binary_ops)
        self.expression_depth_histogram.update(other.expression_depth_histogram)
        self.max_expression_depth_histogram.update(
            other.max_expression_depth_histogram)
        self.nested_scope_depth_histogram.update(
            other.nested_scope_depth_histogram)
        self.literal_suffixes.update(other.literal_suffixes)
        self.literal_types.update(other.literal_types)
        self.parameter_arity_histogram.update(other.parameter_arity_histogram)
        self.max_nested_scope_depth = max(
            self.max_nested_scope_depth, other.max_nested_scope_depth)
        for backend, stages in other.timings.items():
            for stage, bucket in stages.items():
                target = self.timings.setdefault(backend, {}).setdefault(
                    stage, {"seconds": 0.0, "calls": 0})
                target["seconds"] += bucket["seconds"]
                target["calls"] += bucket["calls"]

    def to_dict(self) -> dict[str, Any]:
        executed = self.executed_cases
        unique = len(self.source_counts)
        duplicate = max(0, executed - unique)
        local_reads = self.variable_reads - self.parameter_reads

        operator_by_symbol: Counter[str] = Counter()
        operator_by_symbol.update(self.unary_ops)
        operator_by_symbol.update(self.binary_ops)

        def ratio(numerator: int, denominator: int) -> float:
            return round(numerator / denominator, 6) if denominator else 0.0

        timings: dict[str, Any] = {}
        for backend, stages in self.timings.items():
            timings[backend] = {}
            for stage, bucket in stages.items():
                calls = int(bucket["calls"])
                seconds = float(bucket["seconds"])
                timings[backend][stage] = {
                    "seconds": round(seconds, 6),
                    "calls": calls,
                    "average_seconds": round(seconds / calls, 6) if calls else 0.0,
                }

        assignment_denominator = self.cases_with_assignments
        param_denominator = (
            self.param_changed_across_arg_sets + self.param_unchanged_across_arg_sets)

        return {
            "feature": self.feature,
            "source_coverage": {
                "executed_cases": executed,
                "passed_cases": self.passed_cases,
                "batches": self.batches,
                "unique_sources": unique,
                "duplicate_sources": duplicate,
                "duplicate_rate": ratio(duplicate, executed),
                "unique_rate": ratio(unique, executed),
                "source_hash": "sha256(canonical source with symbol name target)",
            },
            "syntax_features": {
                "operators": {
                    "unary": dict(sorted(self.unary_ops.items())),
                    "binary": dict(sorted(self.binary_ops.items())),
                    "by_symbol": dict(sorted(operator_by_symbol.items())),
                },
                "expression_depth_histogram": {
                    str(key): value
                    for key, value in sorted(self.expression_depth_histogram.items())
                },
                "max_expression_depth_histogram": {
                    str(key): value
                    for key, value in sorted(self.max_expression_depth_histogram.items())
                },
                "expression_roots": self.expression_roots,
                "variable_declarations": self.variable_declarations,
                "assignment_statements": self.assignment_statements,
                "assignment_targets": self.assignment_targets,
                "variable_reads": self.variable_reads,
                "parameter_reads": self.parameter_reads,
                "local_variable_reads": local_reads,
                "chain_assignments": self.chain_assignments,
                "self_updates": self.self_updates,
                "assignments_referencing_variables": self.assignments_referencing_variables,
                "declarations_referencing_variables": self.declarations_referencing_variables,
                "nested_scopes": {
                    "blocks": self.blocks,
                    "max_nested_scope_depth": self.max_nested_scope_depth,
                    "nested_scope_depth_histogram": {
                        str(key): value
                        for key, value in sorted(self.nested_scope_depth_histogram.items())
                    },
                    "shadowing_declarations": self.shadowing_declarations,
                    "programs_with_shadowing": self.programs_with_shadowing,
                    "shadowing_program_ratio": ratio(
                        self.programs_with_shadowing, executed),
                },
                "literals": {
                    "literal_count": self.literal_count,
                    "boundary_literals": self.boundary_literals,
                    "boundary_literal_ratio": ratio(
                        self.boundary_literals, self.literal_count),
                    "suffix_histogram": dict(sorted(self.literal_suffixes.items())),
                    "type_histogram": dict(sorted(self.literal_types.items())),
                },
                "parameter_arity_histogram": {
                    str(key): value
                    for key, value in sorted(self.parameter_arity_histogram.items())
                },
            },
            "semantic_dependency": {
                "returns_referencing_variables": self.returns_referencing_variables,
                "returns_referencing_variables_ratio": ratio(
                    self.returns_referencing_variables, executed),
                "returns_referencing_parameters": self.returns_referencing_parameters,
                "cases_with_assignments": self.cases_with_assignments,
                "cases_without_assignments": self.cases_without_assignments,
                "changed_when_assignments_removed": self.changed_when_assignments_removed,
                "unchanged_when_assignments_removed": self.unchanged_when_assignments_removed,
                "unsafe_when_assignments_removed": self.unsafe_when_assignments_removed,
                "assignment_sensitivity_ratio": ratio(
                    self.changed_when_assignments_removed, assignment_denominator),
                "parameterized_cases": self.parameterized_cases,
                "param_changed_across_arg_sets": self.param_changed_across_arg_sets,
                "param_unchanged_across_arg_sets": self.param_unchanged_across_arg_sets,
                "param_sensitivity_ratio": ratio(
                    self.param_changed_across_arg_sets, param_denominator),
                "semantic_dependency_cases": self.semantic_dependency_cases,
                "semantic_dependency_ratio": ratio(
                    self.semantic_dependency_cases, executed),
            },
            "timings": timings,
        }
