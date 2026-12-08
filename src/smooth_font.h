#ifndef RDL_SMOOTH_FONT_H
#define RDL_SMOOTH_FONT_H

#include <stdint.h>

#include "xsdk/kernel.h"

enum {
    RDL_FONT_BODY = 0,
    RDL_FONT_TITLE = 1,
    RDL_FONT_TILE = 2
};

NTSTATUS rdl_font_open(uint32_t viewport_width, uint32_t viewport_height);
void rdl_font_close(void);
void rdl_font_draw(int32_t x, int32_t y, uint32_t style, float scale, uint32_t argb, const char *text);
void rdl_font_measure(uint32_t style, float scale, const char *text, uint32_t *width, uint32_t *height);
void rdl_font_rect(float x, float y, float width, float height, uint32_t argb);
void rdl_font_round_rect(float x, float y, float width, float height, uint32_t argb);
void rdl_font_outline(float x, float y, float width, float height, float thickness, uint32_t argb);

#endif
