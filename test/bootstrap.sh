#!/usr/bin/env bash
set -euo pipefail
host=$1
stage1=$2
stage2=$3
cc=$4
source_file=$5
build_dir=$6
work="$build_dir/check"
mkdir -p "$work"

cmp "$build_dir/lexer1.s" "$build_dir/lexer2.s"
cmp "$build_dir/lexer1.o" "$build_dir/lexer2.o"
"$stage2" -S "$source_file" > "$work/again.s"
cmp "$build_dir/lexer2.s" "$work/again.s"

cat > "$work/main.c" <<'EOF'
enum Digit { Two = 2, Three, Four };
struct Pair { int a; int b; };
int main(void) {
    struct Pair input = {Two, Three};
    input.b = input.b * Four;
    return input.a + input.b;
}
EOF
for opt in --dump-tokens --dump-ir -S; do
    "$host" "$opt" "$work/main.c" > "$work/host"
    "$stage1" "$opt" "$work/main.c" > "$work/stage1"
    "$stage2" "$opt" "$work/main.c" > "$work/stage2"
    cmp "$work/host" "$work/stage1"
    cmp "$work/host" "$work/stage2"
done
"$cc" -x assembler "$work/stage2" -o "$work/app"
result=0
"$work/app" || result=$?
test "$result" -eq 14
