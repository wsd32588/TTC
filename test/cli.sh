#!/usr/bin/env bash
set -euo pipefail

ttc=$1
compiler=$2
work=$3
samples=$(dirname "$0")
mkdir -p "$work"

check_program() {
    local name=$1 expected=$2 source=$3 functions=${4:-1}
    local base="$work/$name"
    printf '%s\n' "$source" > "$base.c"
    "$ttc" -S "$base.c" > "$base.s"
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

check_program main 14 'int main(void) { return 2 + 3 * 4; }'
check_program nested 7 'int main(void) { { { return 7; } 1 / 0; } 2 / 0; }'
check_program nested_expr 7 'int main(void) { 1; { { return 7; } 2; } 1 / 0; }'
check_program empty 0 'int main(void) {}'
check_program empty_blocks 0 'int main(void) { {} {} }'
check_program fallthrough 0 'int main(void) { 9; }'
check_program plain_expr 4 'int main(void) { 9; return 4; }'
check_program inner_expr 7 'int main(void) { { 1 + 2; } return 7; }'
check_program early 7 'int main(void) { return 7; return 8; }'
check_program multi 4 'int f(void) { return 3; } int main(void) { return 4; }' 2
check_program macro 3 '#define N(x) ((x) + 2)
#define ADD(a, b) ((a) + (b))
int main() { ADD(1, 3); return N(1); }'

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
printf '%s\n' 'int f(void) { return 2; } int main(void) { return 1 / 0; }' > "$work/bad.c"
check_error 'division by zero' -S "$work/bad.c"
