#!/usr/bin/env bash
set -euo pipefail

ttc=$1
work=$2
mkdir -p "$work"

reject() {
    local message=$1
    shift
    if "$ttc" "$@" > "$work/out" 2> "$work/err"; then
        echo "unexpected success: ttc $*" >&2
        exit 1
    fi
    if [[ -s "$work/out" ]] || ! grep -Fq -- "$message" "$work/err"; then
        echo "unexpected output: ttc $*" >&2
        cat "$work/out" "$work/err" >&2
        exit 1
    fi
}

cat > "$work/sample.c" <<'SRC'
#define N 3
int f(void) { return 2 + N * 4; }
int main(void) {}
SRC
src="$work/sample.c"

"$ttc" --help > "$work/help"
for action in --dump-tokens -E --dump-ir -S; do
    grep -Eq "^  $action[[:space:]]" "$work/help"
done
# 在打开文件之前拒绝预留选项，和完全未知的拼写分开诊断。
for action in --dump-ast --verify-ir --dump-mir -c -fsyntax-only; do
    grep -Eq "^  $action[[:space:]].*\[pending\]" "$work/help"
    reject "$action is not supported" "$action" "$work/missing.c"
done
reject 'unknown option --dump-unknown' --dump-unknown "$src"
reject 'usage:' --dump-tokens -E "$src"
reject 'usage:' -S --dump-ir "$src"
reject 'usage:' --dump-ir --dump-ir "$src"
reject 'usage:' --dump-ir
reject 'usage:' --dump-ir "$src" "$src"

"$ttc" "$src" > "$work/default"
"$ttc" --dump-tokens "$src" | diff -u "$work/default" -
"$ttc" --dump-ir "$src" > "$work/sample.ir"
diff -u - "$work/sample.ir" <<'IR'
int f(void) {
ret 14
}

int main(void) {
ret 0
}
IR

# 第二个函数失败时不能留下第一个函数的半份 IR。
printf '%s\n' 'int f(void) {return 1;}' 'int g(void) {return 2}' > "$work/bad.c"
reject ':2: error: expected ;' --dump-ir "$work/bad.c"
printf '%s\n' 'int f(void) {return 1;}' 'int g(void) {return 1/0;}' > "$work/bad.c"
reject 'division by zero' --dump-ir "$work/bad.c"
