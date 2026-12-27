#include "lexer/byte_class.h"

#include <stdio.h>

int main(void) {
    // 覆盖 signed char 转为 int 的负值，以及 unsigned char 的完整范围。
    for (int c = -128; c <= 255; ++c) {
        int digit = c >= '0' && c <= '9';
        int ident = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        int space = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
        if (ttc_is_digit(c) != digit || ttc_is_ident_start(c) != ident || ttc_is_space(c) != space) {
            fprintf(stderr, "unexpected byte classification for %d\n", c);
            return 1;
        }
    }
    return 0;
}
