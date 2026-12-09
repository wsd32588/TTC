#define ID(x) x
#define ADD(a, b) ((a) + (b))
int main(void) {
    return ADD(1, 3) + ADD((2 + 3), 4) + ID(7) + __LINE__;
}
