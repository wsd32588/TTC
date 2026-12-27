#!/usr/bin/env bash
set -euo pipefail
ttc=$1
cc=$2
work=$3
mkdir -p "$work"
cd "$work"

# 同一份 C 分别由宿主和 TTC 编译，跨边界只传 int。
cat > tags.c <<'EOF'
enum Mode { Minus = -2, Next, Scale = 3, Add, };
struct Pair { int x; int y; };
struct Other { int x; };
int compute(int input) {
    struct Pair a = {input, Add};
    struct Pair b = {Next};
    enum Mode factor = Scale;
    b.y = a.x * factor;
    {
        struct Other a;
        a.x = b.y + Minus;
        b.y = a.x;
    }
    return a.y + b.y - b.x;
}
int flags(int Add) {
    struct Pair p = {Add};
    int Scale = 17;
    return p.y + Scale - p.x;
}
int boundary(void) {
    enum Mode value = Next;
    return value < 0;
}
EOF
cat > driver.c <<'EOF'
int compute(int);
int flags(int);
int boundary(void);
int main(void) {
    for (int i = -7; i < 10; i++) {
        if (compute(i) != 3*i+3 || flags(i) != 17-i) return 1;
    }
    return boundary() != 1;
}
EOF
"$cc" tags.c driver.c -o reference
./reference
"$ttc" -S tags.c > tags.s
"$cc" tags.s driver.c -o generated
./generated
"$ttc" --dump-ir tags.c > tags.ir
grep -Fq 'store ' tags.ir
grep -Fq 'load ' tags.ir

reject() {
    printf '%s\n' "$1" > bad.c
    if "$ttc" -S bad.c > bad.s 2> err || [[ -s bad.s ]] || ! grep -Fq "$2" err; then
        echo "unexpected outcome for $1" >&2
        cat err >&2
        exit 1
    fi
}
reject 'struct S { int x; int x; };' 'duplicate struct member'
reject 'enum E { A, A };' 'redefinition of identifier'
reject 'enum E { A }; enum F { A };' 'redefinition of identifier'
reject 'enum E { A = 2147483647, B };' 'int range'
reject 'enum E { A = -2147483649 };' 'int range'
reject 'enum E { A = 2u };' 'int range'
reject 'enum E { A }; struct E { int x; };' 'redefinition of struct or enum tag'
reject 'struct S { int x; }; int f(void){struct S s; return s.y;}' 'unknown struct member'
reject 'struct S { int x; }; int f(void){struct S s; return s;}' "expected '.'"
reject 'struct S { int x; }; int f(void){struct S s={1,2};}' 'invalid struct initializer'
reject 'struct S { int x; }; int f(void){enum S x;}' 'mismatched'
reject 'int f(void){struct Missing x;}' 'unknown'
reject 'struct S { int x; }; int f(void){struct S a; return x;}' 'undeclared identifier'
reject 'enum E { A }; int f(void){ A = 1; }' 'invalid'
