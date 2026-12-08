#include "smooth_font.h"

#include <altivec.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "font_atlas.h"
#include "text_shaders.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

enum {
    CELL_SIZE = 64,
    SOLID_SIZE = 32,
    RING_BYTES = 0x40000,
    RING_BLOCKS = 4,
    CORNER_FLOATS = 4,
    GLYPH_FLOATS = 4 * CORNER_FLOATS,
    GLYPH_BYTES = GLYPH_FLOATS * 4,
    INDICES_PER_GLYPH = 6,
    WAIT_TIMEOUT_MS = 1000,
    FONT_RASTER_SCALE = 2
};

typedef __vector float Quad;

static const uint32_t quad_indices[INDICES_PER_GLYPH] = { 0, 1, 2, 2, 1, 3 };
static const XsdkVertexElement layout[] = {
    { .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
    { .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8 }
};

typedef struct {
    XsdkTexture atlas;
    XsdkTexture solid;
    XsdkTexture rounded;
    XsdkSamplerState sampler;
    XsdkSamplerState solid_sampler;
    XsdkSamplerState rounded_sampler;
    XsdkShader vertex;
    XsdkShader pixel;
    volatile uint32_t *ring;
    uint32_t ring_address;
    XsdkRepeatedIndices indices;
    XsdkBlendState blend;
    XsdkDepthStencilState depth_stencil;
    XsdkRasterState raster;
    uint32_t viewport_width;
    uint32_t viewport_height;
    uint32_t block;
    uint32_t block_glyphs;
    uint32_t fences[RING_BLOCKS];
} SmoothFont;

static SmoothFont font;
enum {
    GLYPHS_PER_BLOCK = RING_BYTES / RING_BLOCKS / GLYPH_BYTES
};

static bool unpack_atlas(uint8_t *out, size_t out_bytes)
{
    size_t input = 0;
    size_t output = 0;
    while (input < RDL_FONT_PACKED_BYTES && output < out_bytes) {
        const uint8_t token = rdl_font_packed[input++];
        if ((token & 0x80u) == 0) {
            const size_t count = token;
            if (count == 0 || output + count > out_bytes)
                return false;
            memset(out + output, 0, count);
            output += count;
        } else {
            const size_t count = token & 0x7Fu;
            if (count == 0 || input + count > RDL_FONT_PACKED_BYTES || output + count > out_bytes)
                return false;
            memcpy(out + output, rdl_font_packed + input, count);
            input += count;
            output += count;
        }
    }
    return input == RDL_FONT_PACKED_BYTES && output == out_bytes;
}

static NTSTATUS make_textures(void)
{
    NTSTATUS status = xsdk_texture_create(
        &font.atlas, XSDK_FORMAT_R8, RDL_FONT_ATLAS_WIDTH, RDL_FONT_ATLAS_HEIGHT, 1, true);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("font: atlas texture creation failed: 0x%08X", (unsigned)status);
        return status;
    }

    uint8_t *pixels = malloc((size_t)RDL_FONT_ATLAS_WIDTH * RDL_FONT_ATLAS_HEIGHT);
    if (!pixels)
        return STATUS_NO_MEMORY;
    const bool unpacked = unpack_atlas(pixels, (size_t)RDL_FONT_ATLAS_WIDTH * RDL_FONT_ATLAS_HEIGHT);
    if (!unpacked) {
        free(pixels);
        xsdk_log_write("font: embedded atlas data was corrupt");
        return STATUS_UNSUCCESSFUL;
    }
    xsdk_texture_upload(&font.atlas, 0, pixels, RDL_FONT_ATLAS_WIDTH);
    free(pixels);
    xsdk_gpu_invalidate(font.atlas.address, font.atlas.size_bytes);

    status = xsdk_texture_create(&font.solid, XSDK_FORMAT_R8, SOLID_SIZE, SOLID_SIZE, 1, true);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("font: solid texture creation failed: 0x%08X", (unsigned)status);
        return status;
    }
    uint8_t solid_pixels[SOLID_SIZE * SOLID_SIZE];
    memset(solid_pixels, 0xFF, sizeof solid_pixels);
    xsdk_texture_upload(&font.solid, 0, solid_pixels, SOLID_SIZE);
    xsdk_gpu_invalidate(font.solid.address, font.solid.size_bytes);

    const XsdkSampler sampler = {
        .mag_filter = XSDK_FILTER_LINEAR,
        .min_filter = XSDK_FILTER_LINEAR,
        .mip_filter = XSDK_FILTER_POINT,
        .address_u = XSDK_ADDRESS_CLAMP,
        .address_v = XSDK_ADDRESS_CLAMP,
        .address_w = XSDK_ADDRESS_CLAMP
    };
    xsdk_texture_sampler_state(&font.sampler, &sampler);
    const XsdkSampler solid_sampler = {
        .mag_filter = XSDK_FILTER_POINT,
        .min_filter = XSDK_FILTER_POINT,
        .mip_filter = XSDK_FILTER_POINT,
        .address_u = XSDK_ADDRESS_CLAMP,
        .address_v = XSDK_ADDRESS_CLAMP,
        .address_w = XSDK_ADDRESS_CLAMP
    };
    xsdk_texture_sampler_state(&font.solid_sampler, &solid_sampler);

    status = xsdk_texture_create(&font.rounded, XSDK_FORMAT_R8, SOLID_SIZE, SOLID_SIZE, 1, true);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("font: rounded texture creation failed: 0x%08X", (unsigned)status);
        return status;
    }
    uint8_t rounded_pixels[SOLID_SIZE * SOLID_SIZE];
    const float radius = 3.0f;
    for (unsigned y = 0; y < SOLID_SIZE; ++y) {
        for (unsigned x = 0; x < SOLID_SIZE; ++x) {
            unsigned covered = 0;
            for (unsigned sy = 0; sy < 4; ++sy) {
                for (unsigned sx = 0; sx < 4; ++sx) {
                    const float px = (float)x + ((float)sx + 0.5f) * 0.25f;
                    const float py = (float)y + ((float)sy + 0.5f) * 0.25f;
                    float cx = px;
                    float cy = py;
                    if (cx < radius) cx = radius;
                    if (cx > (float)SOLID_SIZE - radius) cx = (float)SOLID_SIZE - radius;
                    if (cy < radius) cy = radius;
                    if (cy > (float)SOLID_SIZE - radius) cy = (float)SOLID_SIZE - radius;
                    const float dx = px - cx;
                    const float dy = py - cy;
                    if (dx * dx + dy * dy <= radius * radius)
                        ++covered;
                }
            }
            rounded_pixels[y * SOLID_SIZE + x] = (uint8_t)(covered * 255u / 16u);
        }
    }
    xsdk_texture_upload(&font.rounded, 0, rounded_pixels, SOLID_SIZE);
    xsdk_gpu_invalidate(font.rounded.address, font.rounded.size_bytes);

    const XsdkSampler rounded_sampler = {
        .mag_filter = XSDK_FILTER_LINEAR,
        .min_filter = XSDK_FILTER_LINEAR,
        .mip_filter = XSDK_FILTER_POINT,
        .address_u = XSDK_ADDRESS_CLAMP,
        .address_v = XSDK_ADDRESS_CLAMP,
        .address_w = XSDK_ADDRESS_CLAMP
    };
    xsdk_texture_sampler_state(&font.rounded_sampler, &rounded_sampler);
    return STATUS_SUCCESS;
}

static NTSTATUS make_shaders(void)
{
    NTSTATUS status = xsdk_shader_load(&font.vertex, text_vert.container, text_vert.container_bytes);
    if (NT_SUCCESS(status))
        status = xsdk_shader_load(&font.pixel, text_frag.container, text_frag.container_bytes);
    if (NT_SUCCESS(status))
        status = xsdk_shader_set_vertex_layout(
            &font.vertex, layout, sizeof layout / sizeof layout[0], (const uint32_t[]){ 16 });
    if (!NT_SUCCESS(status))
        xsdk_log_write("font: shader setup failed: 0x%08X", (unsigned)status);
    return status;
}

static NTSTATUS make_ring(void)
{
    const uint32_t index_bytes =
        xsdk_gpu_repeated_index_bytes(quad_indices, INDICES_PER_GLYPH, GLYPHS_PER_BLOCK);
    font.ring = xsdk_gpu_alloc(RING_BYTES + index_bytes);
    if (!font.ring) {
        xsdk_log_write("font: GPU ring allocation failed");
        return STATUS_NO_MEMORY;
    }
    font.ring_address = xsdk_gpu_address(font.ring);
    xsdk_gpu_repeat_indices(
        &font.indices, font.ring + RING_BYTES / 4, quad_indices, INDICES_PER_GLYPH, GLYPHS_PER_BLOCK);
    xsdk_gpu_invalidate(font.indices.address, index_bytes);
    return STATUS_SUCCESS;
}

static void release(void)
{
    if (font.ring)
        xsdk_gpu_free(font.ring);
    xsdk_shader_free(&font.pixel);
    xsdk_shader_free(&font.vertex);
    xsdk_texture_free(&font.rounded);
    xsdk_texture_free(&font.solid);
    xsdk_texture_free(&font.atlas);
    font = (SmoothFont){ 0 };
}

NTSTATUS rdl_font_open(uint32_t viewport_width, uint32_t viewport_height)
{
    if (!viewport_width || !viewport_height)
        return STATUS_INVALID_PARAMETER;
    if (font.ring)
        return font.viewport_width == viewport_width && font.viewport_height == viewport_height ?
            STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    font.viewport_width = viewport_width;
    font.viewport_height = viewport_height;
    NTSTATUS status = make_textures();
    if (NT_SUCCESS(status))
        status = make_shaders();
    if (NT_SUCCESS(status))
        status = make_ring();
    if (!NT_SUCCESS(status)) {
        release();
        return status;
    }

    const XsdkBlend blend = {
        .color_source = XSDK_BLEND_SRC_ALPHA,
        .color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
        .color_op = XSDK_BLEND_OP_ADD,
        .alpha_source = XSDK_BLEND_ONE,
        .alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
        .alpha_op = XSDK_BLEND_OP_ADD,
        .write_mask = XSDK_WRITE_ALL
    };
    const XsdkDepthStencil depth = { .depth_test = false };
    const XsdkRaster raster = { .cull = XSDK_CULL_NONE };
    xsdk_gpu_blend_state(&font.blend, &blend);
    xsdk_gpu_depth_stencil_state(&font.depth_stencil, &depth);
    xsdk_gpu_raster_state(&font.raster, &raster);
    return STATUS_SUCCESS;
}

void rdl_font_close(void)
{
    if (!font.ring)
        return;
    const NTSTATUS status = xsdk_gpu_wait(xsdk_gpu_fence(), WAIT_TIMEOUT_MS);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("font: GPU did not finish; leaving renderer allocations in place: 0x%08X",
                       (unsigned)status);
        font = (SmoothFont){ 0 };
        return;
    }
    release();
}

static float channel(uint32_t value)
{
    return (float)(value & 0xFFu) / 255.0f;
}

static void set_state(uint32_t argb, bool solid, bool rounded)
{
    const float view_width = (float)font.viewport_width;
    const float view_height = (float)font.viewport_height;
    const float to_clip[4] = { 2.0f / view_width, -2.0f / view_height, -1.0f, 1.0f };
    const float colour[4] = {
        channel(argb >> 16), channel(argb >> 8), channel(argb), channel(argb >> 24)
    };
    xsdk_gpu_set_shaders(&font.vertex, &font.pixel);
    xsdk_built_shader_set_literals(&text_vert);
    xsdk_built_shader_set_literals(&text_frag);
    xsdk_gpu_set_vertex_constants(TEXT_VERT_PUSH, to_clip, TEXT_VERT_PUSH_REGISTERS);
    xsdk_gpu_set_pixel_constants(TEXT_FRAG_PUSH, colour, TEXT_FRAG_PUSH_REGISTERS);
    const XsdkTexture *texture = rounded ? &font.rounded : (solid ? &font.solid : &font.atlas);
    const XsdkSamplerState *sampler =
        rounded ? &font.rounded_sampler : (solid ? &font.solid_sampler : &font.sampler);
    xsdk_gpu_set_texture(TEXT_FRAG_SAMPLER_0_0, texture, sampler);
    xsdk_gpu_set_blend(&font.blend);
    xsdk_gpu_set_depth_stencil(&font.depth_stencil);
    xsdk_gpu_set_raster(&font.raster);
}

static void draw_piece(uint32_t first)
{
    const uint32_t count = font.block_glyphs - first;
    if (!count)
        return;
    const uint32_t address = font.ring_address +
        (font.block * GLYPHS_PER_BLOCK + first) * GLYPH_BYTES;
    xsdk_gpu_invalidate(address, count * GLYPH_BYTES);
    xsdk_gpu_set_vertices(0, address, count * GLYPH_BYTES);
    xsdk_gpu_draw_indexed(
        XSDK_PRIMITIVE_TRIANGLE_LIST, font.indices.address, count * INDICES_PER_GLYPH, false);
}

static void next_block(void)
{
    font.fences[font.block] = xsdk_gpu_fence();
    font.block = (font.block + 1) % RING_BLOCKS;
    font.block_glyphs = 0;
    const NTSTATUS status = xsdk_gpu_wait(font.fences[font.block], WAIT_TIMEOUT_MS);
    if (!NT_SUCCESS(status))
        xsdk_log_write("font: vertex ring wait failed: 0x%08X", (unsigned)status);
}

static void put_quad(
    float left, float top, float right, float bottom,
    float u, float v, float u_right, float v_bottom)
{
    if (font.block_glyphs == GLYPHS_PER_BLOCK)
        next_block();

    float *const slot = (float *)(uintptr_t)&font.ring[
        (font.block * GLYPHS_PER_BLOCK + font.block_glyphs) * GLYPH_FLOATS];
    vec_st((Quad){ left - 0.5f, top - 0.5f, u, v }, 0, slot);
    vec_st((Quad){ right - 0.5f, top - 0.5f, u_right, v }, 16, slot);
    vec_st((Quad){ left - 0.5f, bottom - 0.5f, u, v_bottom }, 32, slot);
    vec_st((Quad){ right - 0.5f, bottom - 0.5f, u_right, v_bottom }, 48, slot);
    ++font.block_glyphs;
}

void rdl_font_draw(int32_t x, int32_t y, uint32_t style, float scale, uint32_t argb, const char *text)
{
    if (!font.ring || style > RDL_FONT_TILE || !text || scale <= 0.0f)
        return;
    set_state(argb, false, false);
    const float atlas_width = (float)RDL_FONT_ATLAS_WIDTH;
    const float atlas_height = (float)RDL_FONT_ATLAS_HEIGHT;
    float pen_x = (float)x;
    float baseline_y = (float)y + ((float)rdl_font_ascent[style] / (float)FONT_RASTER_SCALE) * scale;
    const float origin_x = (float)x;
    if (font.block_glyphs == GLYPHS_PER_BLOCK)
        next_block();
    uint32_t first = font.block_glyphs;

    for (const unsigned char *at = (const unsigned char *)text; *at; ++at) {
        const unsigned char byte = *at;
        if (byte == '\n') {
            pen_x = origin_x;
            baseline_y += ((float)rdl_font_line_height[style] / (float)FONT_RASTER_SCALE) * scale;
            continue;
        }
        unsigned char character = byte;
        if (character < RDL_FONT_FIRST_CHAR ||
            character >= RDL_FONT_FIRST_CHAR + RDL_FONT_GLYPH_COUNT)
            character = '?';
        const RdlFontGlyph *glyph =
            &rdl_font_glyphs[style][character - RDL_FONT_FIRST_CHAR];
        if (glyph->width && glyph->height) {
            const float left = pen_x + ((float)glyph->bearing_x / (float)FONT_RASTER_SCALE) * scale;
            const float top = baseline_y + ((float)glyph->bearing_y / (float)FONT_RASTER_SCALE) * scale;
            const float right = left + ((float)glyph->width / (float)FONT_RASTER_SCALE) * scale;
            const float bottom = top + ((float)glyph->height / (float)FONT_RASTER_SCALE) * scale;
            const float u = (float)glyph->u / atlas_width;
            const float v = (float)glyph->v / atlas_height;
            const float u_right = (float)(glyph->u + glyph->width) / atlas_width;
            const float v_bottom = (float)(glyph->v + glyph->height) / atlas_height;
            put_quad(left, top, right, bottom, u, v, u_right, v_bottom);
        }
        pen_x += ((float)glyph->advance_q6 / (64.0f * (float)FONT_RASTER_SCALE)) * scale;
        if (font.block_glyphs == GLYPHS_PER_BLOCK) {
            draw_piece(first);
            next_block();
            first = 0;
        }
    }
    draw_piece(first);
}

void rdl_font_measure(uint32_t style, float scale, const char *text, uint32_t *width, uint32_t *height)
{
    if (!width || !height || style > RDL_FONT_TILE || !text || scale <= 0.0f) {
        if (width) *width = 0;
        if (height) *height = 0;
        return;
    }
    uint32_t longest_q6 = 0;
    uint32_t line_q6 = 0;
    uint32_t lines = 1;
    for (const unsigned char *at = (const unsigned char *)text; *at; ++at) {
        if (*at == '\n') {
            if (line_q6 > longest_q6)
                longest_q6 = line_q6;
            line_q6 = 0;
            ++lines;
            continue;
        }
        unsigned char character = *at;
        if (character < RDL_FONT_FIRST_CHAR ||
            character >= RDL_FONT_FIRST_CHAR + RDL_FONT_GLYPH_COUNT)
            character = '?';
        line_q6 += rdl_font_glyphs[style][character - RDL_FONT_FIRST_CHAR].advance_q6;
    }
    if (line_q6 > longest_q6)
        longest_q6 = line_q6;
    const float measured_width = ((float)longest_q6 / (64.0f * (float)FONT_RASTER_SCALE)) * scale;
    const float measured_height = ((float)(lines * rdl_font_line_height[style]) / (float)FONT_RASTER_SCALE) * scale;
    *width = (uint32_t)(measured_width + 0.9999f);
    *height = (uint32_t)(measured_height + 0.9999f);
}

void rdl_font_rect(float x, float y, float width, float height, uint32_t argb)
{
    if (!font.ring || width <= 0.0f || height <= 0.0f)
        return;
    set_state(argb, true, false);
    if (font.block_glyphs == GLYPHS_PER_BLOCK)
        next_block();
    const uint32_t first = font.block_glyphs;
    put_quad(x, y, x + width, y + height, 0.0f, 0.0f, 1.0f, 1.0f);
    draw_piece(first);
}

void rdl_font_round_rect(float x, float y, float width, float height, uint32_t argb)
{
    if (!font.ring || width <= 0.0f || height <= 0.0f)
        return;
    set_state(argb, false, true);
    if (font.block_glyphs == GLYPHS_PER_BLOCK)
        next_block();
    const uint32_t first = font.block_glyphs;
    const float inset = 0.5f / (float)SOLID_SIZE;
    put_quad(x, y, x + width, y + height,
             inset, inset, 1.0f - inset, 1.0f - inset);
    draw_piece(first);
}

void rdl_font_outline(float x, float y, float width, float height, float thickness, uint32_t argb)
{
    if (thickness <= 0.0f)
        return;
    rdl_font_rect(x, y, width, thickness, argb);
    rdl_font_rect(x, y + height - thickness, width, thickness, argb);
    rdl_font_rect(x, y + thickness, thickness, height - 2.0f * thickness, argb);
    rdl_font_rect(x + width - thickness, y + thickness, thickness, height - 2.0f * thickness, argb);
}
