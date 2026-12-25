"""C integer types and semantics for the TTC differential generator.

The generator only emits a subset of C whose arithmetic is fully defined:
signed overflow, division by zero, and INT_MIN / -1 are rejected while
building an expression.  Unsigned arithmetic is explicitly reduced modulo
2**bits.  Negative division and remainder use C's truncation-toward-zero
rules, never Python's floor division.
"""

from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True)
class CIntType:
    name: str
    bits: int
    signed: bool
    rank: int

    @property
    def min_value(self) -> int:
        if not self.signed:
            return 0
        return -(1 << (self.bits - 1))

    @property
    def max_value(self) -> int:
        if not self.signed:
            return (1 << self.bits) - 1
        return (1 << (self.bits - 1)) - 1

    @property
    def mask(self) -> int:
        return (1 << self.bits) - 1

    @property
    def unsigned_type(self) -> "CIntType":
        return _UNSIGNED_BY_RANK[self.rank]


I32 = CIntType("int", 32, True, 3)
U32 = CIntType("unsigned int", 32, False, 3)
I64_LONG = CIntType("long", 64, True, 4)
U64_LONG = CIntType("unsigned long", 64, False, 4)
I64_LLONG = CIntType("long long", 64, True, 5)
U64_LLONG = CIntType("unsigned long long", 64, False, 5)

_UNSIGNED_BY_RANK = {
    3: U32,
    4: U64_LONG,
    5: U64_LLONG,
}

ALL_TYPES = (I32, U32, I64_LONG, U64_LONG, I64_LLONG, U64_LLONG)
INT_MIN = I32.min_value
INT_MAX = I32.max_value


class UnsafeOperation(ValueError):
    """The generator must not emit an operation that has undefined C behavior."""

    def __init__(self, reason: str) -> None:
        super().__init__(reason)
        self.reason = reason


class LiteralError(ValueError):
    """A decimal literal suffix/value combination is not representable."""


def integer_promotion(type_: CIntType) -> CIntType:
    # This generator only produces int/unsigned int/long/... types, all of
    # which already have rank >= int, so integer promotion is the identity.
    return type_


def usual_arithmetic_conversion(lhs: CIntType, rhs: CIntType) -> CIntType:
    """C usual arithmetic conversions for the supported integer types."""
    left = integer_promotion(lhs)
    right = integer_promotion(rhs)

    if left == right:
        return left

    if left.signed == right.signed:
        return left if left.rank > right.rank else right

    signed = left if left.signed else right
    unsigned = right if left.signed else left

    if unsigned.rank >= signed.rank:
        return unsigned
    if signed.bits > unsigned.bits:
        return signed
    return signed.unsigned_type


def convert_value(value: int, source: CIntType, target: CIntType) -> int:
    """Convert an integer value between C integer types.

    Callers ensure that conversions to signed `int` (variable assignment and
    function return) are in range; the result is then exact.  For unsigned
    targets this implements modulo 2**bits, which is the normal C conversion.
    """
    del source  # Only the destination width/signedness matters for bit patterns.
    bits = target.bits
    value &= (1 << bits) - 1
    if target.signed and value >= (1 << (bits - 1)):
        value -= 1 << bits
    return value


def literal_type(value: int, suffix: str) -> CIntType:
    """Mirror TTC's decimal_literal_type() for accepted decimal suffixes."""
    if value < 0 or value > (1 << 64) - 1:
        raise LiteralError("decimal literal is outside uint64 range")

    lower = suffix.lower()
    if "l" in suffix and ("lL" in suffix or "Ll" in suffix):
        raise LiteralError("mixed-case long suffix is rejected by TTC")

    if lower == "":
        candidates = (I32, I64_LONG, I64_LLONG)
    elif lower == "u":
        candidates = (U32, U64_LONG, U64_LLONG)
    elif lower == "l":
        candidates = (I64_LONG, I64_LLONG)
    elif lower in ("ul", "lu"):
        candidates = (U64_LONG, U64_LLONG)
    elif lower == "ll":
        candidates = (I64_LLONG,)
    elif lower in ("ull", "llu"):
        candidates = (U64_LLONG,)
    else:
        raise LiteralError(f"invalid decimal literal suffix {suffix!r}")

    for candidate in candidates:
        if value <= candidate.max_value:
            return candidate
    raise LiteralError(f"value {value} does not fit suffix {suffix!r}")


def c_div(lhs: int, rhs: int) -> int:
    """C99 truncation-toward-zero division (not Python's floor division)."""
    if rhs == 0:
        raise UnsafeOperation("division by zero")
    quotient = abs(lhs) // abs(rhs)
    if (lhs < 0) != (rhs < 0):
        return -quotient
    return quotient


def c_mod(lhs: int, rhs: int) -> int:
    """C99 remainder: the result has the sign of the dividend."""
    if rhs == 0:
        raise UnsafeOperation("modulo by zero")
    remainder = abs(lhs) % abs(rhs)
    if lhs < 0:
        return -remainder
    return remainder


def unary_op(op: str, operand_type: CIntType, operand: int) -> tuple[CIntType, int]:
    """Apply a supported unary operator and return (result type, value)."""
    if op == "+":
        result_type = integer_promotion(operand_type)
        return result_type, convert_value(operand, operand_type, result_type)

    if op == "~":
        result_type = integer_promotion(operand_type)
        value = convert_value(operand, operand_type, result_type)
        if result_type.signed:
            return result_type, ~value
        return result_type, (~value) & result_type.mask

    if op == "-":
        result_type = integer_promotion(operand_type)
        value = convert_value(operand, operand_type, result_type)
        if result_type.signed:
            if value == result_type.min_value:
                raise UnsafeOperation("signed unary minus overflow")
            return result_type, -value
        return result_type, (-value) & result_type.mask

    raise UnsafeOperation(f"unsupported unary operator {op!r}")


def binary_op(
    op: str,
    lhs_type: CIntType,
    lhs: int,
    rhs_type: CIntType,
    rhs: int,
) -> tuple[CIntType, int]:
    """Apply a supported binary operator, rejecting C undefined behavior."""
    result_type = usual_arithmetic_conversion(lhs_type, rhs_type)
    left = convert_value(lhs, lhs_type, result_type)
    right = convert_value(rhs, rhs_type, result_type)

    if op in ("+", "-", "*"):
        if op == "+":
            raw = left + right
        elif op == "-":
            raw = left - right
        else:
            raw = left * right
        if result_type.signed:
            if raw < result_type.min_value or raw > result_type.max_value:
                raise UnsafeOperation("signed overflow")
            return result_type, raw
        return result_type, raw & result_type.mask

    if op in ("/", "%"):
        if right == 0:
            raise UnsafeOperation("division by zero")
        if result_type.signed and left == result_type.min_value and right == -1:
            raise UnsafeOperation("INT_MIN / -1 is undefined")
        if op == "/":
            return result_type, c_div(left, right)
        return result_type, c_mod(left, right)

    raise UnsafeOperation(f"unsupported binary operator {op!r}")
