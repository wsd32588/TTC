#!/usr/bin/env bash
set -euo pipefail

ttc=$1
compiler=$2
work=$3
emit_expr=${4:-}
samples=$(dirname "$0")
mkdir -p "$work"

check_binary() {
    local name=$1 expected=$2 functions=${3:-1}
    local base="$work/$name"
    "$compiler" "$base.s" -o "$base"

    local status=0
    "$base" || status=$?
    if [[ $status != "$expected" ]]; then
        echo "$name returned $status, expected $expected" >&2
        exit 1
    fi
    if [[ $(grep -cE '^[[:space:]]*ret[[:space:]]*$' "$base.s") != "$functions" ]]; then
        echo "$name has an unexpected number of ret instructions" >&2
        exit 1
    fi
}

check_program() {
    local name=$1 expected=$2 source=$3 functions=${4:-1}
    printf '%s\n' "$source" > "$work/$name.c"
    "$ttc" -S "$work/$name.c" > "$work/$name.s"
    check_binary "$name" "$expected" "$functions"
}

check_both_modes() {
    local name=$1 expected=$2 source=$3
    check_program "$name" "$expected" "$source"
    if [[ -n $emit_expr ]]; then
        "$emit_expr" "$source" > "$work/$name-ops.s"
        check_binary "$name-ops" "$expected"
    fi
}

check_expression() {
    check_both_modes "$1" "$2" "int main(void) { return $3; }"
}

check_error() {
    local message=$1
    shift
    if "$ttc" "$@" > "$work/stdout" 2> "$work/stderr"; then
        echo "unexpected success for ttc $*" >&2
        exit 1
    fi
    if [[ -s "$work/stdout" ]] || ! grep -Fq "$message" "$work/stderr"; then
        echo "unexpected output for ttc $*" >&2
        cat "$work/stdout" "$work/stderr" >&2
        exit 1
    fi
}

check_expression main 14 '2 + 3 * 4'
check_expression zero 0 '3 - 3'
check_expression signed 30 '(8 - (3 - 2)) * 5 + 2 * (-7 / 3) + (-7 % 3)'
check_expression unary 3 '!0 + !4294967296 + ~(-3) + +0'
check_both_modes wrap 3 "$(cat "$samples/benchmark_wrap.c")"
check_expression wrap_add 1 '!(4294967295u + 1u)'
check_expression wrap_sub 1 '(0u - 1u) / 2147483648u'
check_expression unsigned_neg 1 '(-1u) / 4294967295LL'
check_expression unsigned_not 1 '(~0u) / 4294967295LL'
check_expression mixed_div 1 '(-1 / 2u) % 3u'
check_expression wide_unsigned 1 '18446744073709551615ULL % 7ULL'
check_expression wide_div 2 '18446744073709551615ULL / 9223372036854775807ULL'
check_expression signed_widen 1 '(1 - 4) / 2LL + 2'
check_expression signed_rem 2 '(-7 % 3) / 2LL + 2'
check_expression wide_mul 5 '(305419896LL * 64LL) % 7LL'
grep -Eq '^[[:space:]]*mov rax, 14$' "$work/main.s"
grep -Eq '^[[:space:]]*mov rax, 0$' "$work/zero.s"
if [[ -n $emit_expr ]]; then
    grep -Eq '^[[:space:]]*imul ' "$work/main-ops.s"
    grep -Eq '^[[:space:]]*add ' "$work/main-ops.s"
    grep -Eq '^[[:space:]]*idiv ' "$work/signed-ops.s"

    # 如果关闭折叠时仍先求值，编译会因除零失败。这里只汇编，不执行。
    "$emit_expr" 'int main(void) { return 1 / (3 - 3); }' > "$work/no-fold.s"
    grep -Eq '^[[:space:]]*sub ' "$work/no-fold.s"
    grep -Eq '^[[:space:]]*idiv ' "$work/no-fold.s"
    "$compiler" -c "$work/no-fold.s" -o "$work/no-fold.o"
fi
check_program nested 7 'int main(void) { { { return 7; } 1 / 0; } 2 / 0; }'
check_program nested_expr 7 'int main(void) { 1; { { return 7; } 2; } 1 / 0; }'
check_program empty 0 'int main(void) {}'
check_program empty_blocks 0 'int main(void) { {} {} }'
check_program fallthrough 0 'int main(void) { 9; }'
check_program plain_expr 4 'int main(void) { 9; return 4; }'
check_program inner_expr 7 'int main(void) { { 1 + 2; } return 7; }'
check_program early 7 'int main(void) { return 7; return 8; }'
# do 至少执行一次。continue 要先检查尾部条件，break 必须跳过条件的副作用。
check_both_modes do_once 1 'int main(void) { int x = 0; do x = x + 1; while (0); return x; }'
check_both_modes do_continue 3 'int main(void) {
    int i = 0;
    do { i = i + 1; continue; i = 99; } while (i < 3);
    return i;
}'
check_both_modes do_break 7 'int main(void) {
    int x = 7;
    do { break; x = 8; } while (x = 0);
    return x;
}'
check_both_modes do_return 5 'int main(void) { do return 5; while (1 / 0); return 9; }'
check_both_modes nested_loops 24 'int main(void) {
    int i = 0;
    int sum = 0;
    while (i < 3) {
        i = i + 1;
        do {
            if (i == 2) break;
            sum = sum + i;
        } while (0);
        if (i == 2) continue;
        sum = sum + 10;
    }
    return sum;
}'
check_program multi 4 'int f(void) { return 3; } int main(void) { return 4; }' 2
check_program void_returns 14 'void f(void) { { return; } 1 / 0; } void g(int x) {} int main(void) { return 2 + 3 * 4; }' 3
check_program macro 3 '#define N(x) ((x) + 2)
#define ADD(a, b) ((a) + (b))
int main() { ADD(1, 3); return N(1); }'
check_program comments 7 '// header
/* line two
   line three */ int/**/main(void) {
    return 12 /**// 4 + __LINE__; // division
}'
check_program macro_comment 3 '/* header */ #define N 6 /* value */ // trailing
int main(void) { return N / 2; }'
printf '%s\r\n%s' '"// /* literal */" /**/ 1/**/2' '// at EOF' > "$work/comments-pp.c"
"$ttc" -E "$work/comments-pp.c" > "$work/comments.i"
printf '%s\n' '"// /* literal */" 1 2' | diff -u - "$work/comments.i"
printf '%s\n' 'int main(void) {}' '/*/' > "$work/unterminated.c"
check_error ':2: error: invalid token' -S "$work/unterminated.c"
printf '%s\n' '#define UNUSED 1 /* unfinished' > "$work/unterminated.c"
check_error ':1: error: invalid token' -E "$work/unterminated.c"

"$ttc" "$work/main.c" > "$work/tokens"
grep -Fq ':1:1: KwInt "int"' "$work/tokens"
"$ttc" -E "$samples/function_macros.c" > "$work/macros.i"
diff -u "$samples/function_macros.expected" "$work/macros.i"

check_error 'usage:' -E -S "$work/main.c"
check_error 'usage:' -S
check_error 'invalid token' -E "$samples/function_macro_wrong_arity.c"
check_error 'invalid token' -S "$samples/function_macro_wrong_arity.c"
printf '%s\n' 'int f(void) {}' 'int main(void) { return 1 }' > "$work/bad.c"
check_error ':2: error: expected ;' -S "$work/bad.c"
printf '%s\n' 'int main(void) { do {} while (0) return 1; }' > "$work/bad.c"
check_error ':1: error: expected ;' -S "$work/bad.c"
printf '%s\n' 'int f(void) { return 2; } int main(void) { return 1 / 0; }' > "$work/bad.c"
check_error 'division by zero' -S "$work/bad.c"
printf '%s\n' 'int main(void) { return 1 / (3 - 3); }' > "$work/bad.c"
check_error 'division by zero' -S "$work/bad.c"
printf '%s\n' 'int main(void) { return 9223372036854775807 + 1; }' > "$work/bad.c"
check_error 'overflow' -S "$work/bad.c"

# 短路条件、! 极性翻转、值语境 &&/|| 与赋值窄化
check_program sc_if_and_0 2 'int main(void) { int r = 2; if (0 && 1 / 0) r = 1; return r; }'
check_program sc_if_or_1 1 'int main(void) { int r = 2; if (1 || 1 / 0) r = 1; return r; }'
check_program sc_if_not_and_0 1 'int main(void) { int r = 2; if (!(0 && 1 / 0)) r = 1; return r; }'
check_program sc_if_not_or_1 2 'int main(void) { int r = 2; if (!(1 || 1 / 0)) r = 1; return r; }'
check_program sc_if_not_vars 1 'int main(void) { int a = 1; int b = 0; int r = 2; if (!(a && b)) r = 1; return r; }'
check_program sc_if_var_div0 2 'int main(void) { int a = 0; int r = 2; if (a && 1 / 0) r = 1; return r; }'
check_program sc_if_side_effect 0 'int main(void) { int a = 0; if (0 && (a = 1)) a = 9; return a; }'
check_program sc_val_and_0 0 'int main(void) { return 0 && 1 / 0; }'
check_program sc_val_or_1 1 'int main(void) { return 1 || 1 / 0; }'
check_program sc_val_mix 2 'int main(void) { int a = 2; int b = 3; int c = 0; int d = 5; return (a && b) + (c || d); }'
check_program sc_val_side_effect 51 'int main(void) { int x = 2; int a = 0; int r = x && (a = 5); return a * 10 + r; }'
check_program sc_val_wide_rhs 1 'int main(void) { int a = 1; return a && (a + 4294967295LL); }'
check_program assign_trunc_imm 2 'int main(void) { int a = 0; int r = 2; if (a = 4294967296LL) r = 1; return r; }'
check_program assign_trunc_res 2 'int main(void) { int a = 0; int b = 1; int r = 2; if (a = (b - 1 + 4294967296LL)) r = 1; return r; }'
check_program assign_trunc_neg 1 'int main(void) { int a = 0; return (a = -1) < 0; }'
printf '%s\n' 'int main(void) { return 1 && 1 / 0; }' > "$work/bad.c"
check_error 'division by zero' -S "$work/bad.c"
printf '%s\n' 'int main(void) { int a = 0; if ((a || 1) && 1 / 0) return 1; return 2; }' > "$work/bad.c"
check_error 'division by zero' -S "$work/bad.c"

# for 循环：作用域遮蔽、break/continue 步进、子句省略与常量条件短路
check_both_modes for_normal 10 'int main(void) {
    int s = 0;
    for (int i = 0; i < 5; i = i + 1) s = s + i;
    return s;
}'
check_both_modes for_expr_init 4 'int main(void) {
    int i = 0;
    int s = 0;
    for (i = 1; i <= 4; i = i + 1) s = s + 1;
    return s;
}'
check_both_modes for_scope 109 'int main(void) {
    int i = 99;
    int s = 0;
    for (int i = 0; i < 5; i = i + 1) s = s + i;
    return i + s;
}'
check_both_modes for_shadow_body 30 'int main(void) {
    int s = 0;
    for (int i = 0; i < 3; i = i + 1) {
        int i = 10;
        s = s + i;
    }
    return s;
}'
check_both_modes for_continue 8 'int main(void) {
    int s = 0;
    for (int i = 0; i < 5; i = i + 1) {
        if (i == 2) continue;
        s = s + i;
    }
    return s;
}'
check_both_modes for_break 3 'int main(void) {
    int s = 0;
    for (int i = 0; i < 10; i = i + 1) {
        if (i == 3) break;
        s = s + i;
    }
    return s;
}'
check_both_modes for_nested 12 'int main(void) {
    int s = 0;
    for (int i = 0; i < 3; i = i + 1) {
        for (int j = 0; j < 4; j = j + 1) {
            if (j == 2) break;
            s = s + i + j;
        }
        s = s + 1;
    }
    return s;
}'
check_both_modes for_no_step 6 'int main(void) {
    int s = 0;
    for (int i = 0; i < 4; ) {
        s = s + i;
        i = i + 1;
    }
    return s;
}'
check_both_modes for_no_cond_break 6 'int main(void) {
    int s = 0;
    for (int i = 0; ; i = i + 1) {
        if (i == 4) break;
        s = s + i;
    }
    return s;
}'
check_both_modes for_no_init 3 'int main(void) {
    int i = 0;
    for (; i < 3; i = i + 1) ;
    return i;
}'
check_both_modes for_all_empty 7 'int main(void) { for (;;) return 7; }'
check_both_modes for_continue_return 3 'int main(void) {
    for (int i = 0; 1; i = i + 1) {
        if (i < 3) continue;
        return i;
    }
}'
check_program for_zero 8 'int main(void) { for (int i = 0; 0; 1 / 0) { 1 / 0; } return 8; }'
printf '%s\n' 'int main(void) { for (int i = 0; i < 3; i = i + 1) {} return i; }' > "$work/bad.c"
check_error ':1: error: undeclared identifier' -S "$work/bad.c"
printf '%s\n' 'int main(void) { for (int i = 0; i < 3) {} }' > "$work/bad.c"
check_error ':1: error: expected ;' -S "$work/bad.c"
printf '%s\n' 'int main(void) { for (int i = 0; 1; i = i + 1) { 1 / 0; } }' > "$work/bad.c"
check_error 'division by zero' -S "$work/bad.c"
