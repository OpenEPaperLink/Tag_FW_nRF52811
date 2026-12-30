// Release builds (QUIET, the Makefile's default): no UART log. Force-included in front of every source, so printf, puts
// and putchar compile to nothing, arguments and all: log calls must not do work that matters. The UART stays off.
// A debug build (make LOG=1) has the log, at 115200 baud on the tag's TX pin.
#pragma once
#include <stdio.h>
#ifdef __cplusplus
#include <cstdio>
#endif
#undef printf
#undef puts
#undef putchar
#define printf(...) ((void)0)
#define puts(s) ((void)0)
#define putchar(c) ((void)0)
