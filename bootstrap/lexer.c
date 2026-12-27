// 此文件同时由宿主 C 编译器和 TTC 编译。TTC 目前只接收十进制整数。
enum Ascii {
    Tab = 9, LineFeed, VerticalTab, FormFeed, CarriageReturn,
    Space = 32,
    DigitFirst = 48, DigitLast = 57,
    UpperFirst = 65, UpperLast = 90,
    Underscore = 95,
    LowerFirst = 97, LowerLast = 122
};

struct Range {
    int first;
    int last;
};

int ttc_is_digit(int c) {
    struct Range digits = {DigitFirst, DigitLast};
    if (c < digits.first) return 0;
    return c <= digits.last;
}

int ttc_is_ident_start(int c) {
    if (c == Underscore) return 1;
    struct Range letters = {UpperFirst, UpperLast};
    if (c >= LowerFirst) {
        letters.first = LowerFirst;
        letters.last = LowerLast;
    }
    if (c < letters.first) return 0;
    return c <= letters.last;
}

int ttc_is_space(int c) {
    if (c == Space) return 1;
    if (c < Tab) return 0;
    return c <= CarriageReturn;
}
