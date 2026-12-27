#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// 只跨边界传 int，字符判断返回 0 或 1。实现见 bootstrap/lexer.c。
int ttc_is_digit(int c);
int ttc_is_ident_start(int c);
int ttc_is_space(int c);

#ifdef __cplusplus
}
#endif
