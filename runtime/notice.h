#pragma once
#include "runtime.h"

enum { NOTICE_MAX = 160 };

void notice_text_drawn(const uint8_t *text, int length, Rect on_screen);
const char *notice_prompt(void);
