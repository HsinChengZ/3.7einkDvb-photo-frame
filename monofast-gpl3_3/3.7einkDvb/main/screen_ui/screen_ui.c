#include "screen_ui.h"
#include "font_gb2312.h"
#include "pin_map.h"
#include "screen_rotation.h"

#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include "esp_log.h"
#include "qrcode.h"
#include "screen_driver.h"

static const char *TAG = "screen_ui";

#define FONT_W  5
#define FONT_H  7
/* 5x7 列优先，bit0=顶行。覆盖 URL 常用字符。 */
static const uint8_t k_font[96][5] = {
    {0,0,0,0,0}, {0,0,0x5F,0,0}, {0,7,0,7,0}, {0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62}, {0x36,0x49,0x55,0x22,0x50},
    {0,5,3,0,0}, {0,0x1C,0x22,0x41,0}, {0,0x41,0x22,0x1C,0}, {0x14,8,0x3E,8,0x14},
    {8,8,0x3E,8,8}, {0,0x50,0x30,0,0}, {8,8,8,8,8}, {0,0x60,0x60,0,0},
    {0x20,0x10,8,4,2}, {0x3E,0x51,0x49,0x45,0x3E}, {0,0x42,0x7F,0x40,0},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31}, {0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {1,0x71,9,5,3},
    {0x36,0x49,0x49,0x49,0x36}, {6,0x49,0x49,0x29,0x1E}, {0,0x36,0x36,0,0},
    {0,0x56,0x36,0,0}, {8,0x14,0x22,0x41,0}, {0x14,0x14,0x14,0x14,0x14},
    {0,0x41,0x22,0x14,8}, {2,1,0x51,9,6}, {0x32,0x49,0x79,0x41,0x3E},
    {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,9,9,9,1},
    {0x3E,0x41,0x49,0x49,0x7A}, {0x7F,8,8,8,0x7F}, {0,0x41,0x7F,0x41,0},
    {0x20,0x40,0x41,0x3F,1}, {0x7F,8,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,2,0x0C,2,0x7F}, {0x7F,4,8,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,9,9,9,6}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,9,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {1,1,0x7F,1,1}, {0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,8,0x14,0x63},
    {7,8,0x70,8,7}, {0x61,0x51,0x49,0x45,0x43}, {0,0x7F,0x41,0x41,0},
    {2,4,8,0x10,0x20}, {0,0x41,0x41,0x7F,0}, {4,2,1,2,4}, {0x40,0x40,0x40,0x40,0x40},
    {0,1,2,4,0}, {0x20,0x54,0x54,0x54,0x78}, {0x7F,0x48,0x44,0x44,0x38},
    {0x38,0x44,0x44,0x44,0x20}, {0x38,0x44,0x44,0x48,0x7F}, {0x38,0x54,0x54,0x54,0x18},
    {8,0x7E,9,1,2}, {0x0C,0x52,0x52,0x52,0x3E}, {0x7F,8,4,4,0x78},
    {0,0x44,0x7D,0x40,0}, {0x20,0x40,0x44,0x3D,0}, {0x7F,0x10,0x28,0x44,0},
    {0,0x41,0x7F,0x40,0}, {0x7C,4,0x18,4,0x78}, {0x7C,8,4,4,0x78},
    {0x38,0x44,0x44,0x44,0x38}, {0x7C,0x14,0x14,0x14,8}, {8,0x14,0x14,0x18,0x7C},
    {0x7C,8,4,4,8}, {0x48,0x54,0x54,0x54,0x20}, {4,0x3F,0x44,0x40,0x20},
    {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C}, {0x3C,0x40,0x30,0x40,0x3C},
    {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C}, {0x44,0x64,0x54,0x4C,0x44},
    {0,8,0x36,0x41,0}, {0,0,0x7F,0,0}, {0,0x41,0x36,8,0}, {8,4,8,0x10,8}, {0,0,0,0,0},
};

typedef struct {
    uint8_t modules[QR_MAX_SIZE * QR_MAX_SIZE];
    int qr_size;
    int scale;
    int origin_x;
    int origin_y;
    const char *title;
    const char *url;
    size_t sent;
    int last_x;
    uint8_t col[SCREEN_HEIGHT];
} qr_stream_t;

/* Setup text and LAN QR share the same column buffer. Only the UI task uses it. */
static qr_stream_t s_stream;
static int ui_width=SCREEN_WIDTH, ui_height=SCREEN_HEIGHT;
static unsigned ui_rotation;
static char saved_title[48], saved_url[96];
static bool s_menu_mode, s_menu_confirm, s_menu_yes;
static size_t s_menu_count, s_menu_selected;
static char s_menu_names[5][96];

static int font_index(char c)
{
    if (c < 32 || c > 126) {
        return 0;
    }
    return c - 32;
}

static uint8_t glyph_pixel(char c, int gx, int gy)
{
    if (gx < 0 || gx >= FONT_W || gy < 0 || gy >= FONT_H) {
        return 0;
    }
    return (k_font[font_index(c)][gx] >> gy) & 1;
}

static void draw_text_row(uint8_t *col, int x, int y, const char *text, int scale)
{
    int len = (int)strlen(text);
    int tw = len * (FONT_W + 1) * scale - scale;
    int start_x = (ui_width - tw) / 2;
    if (x < start_x || x >= start_x + tw) {
        return;
    }
    int local = x - start_x;
    int cell = FONT_W + 1;
    int ci = local / (cell * scale);
    int ox = (local / scale) % cell;
    if (ci < 0 || ci >= len || ox >= FONT_W) {
        return;
    }
    for (int gy = 0; gy < FONT_H; gy++) {
        if (!glyph_pixel(text[ci], ox, gy)) {
            continue;
        }
        for (int s = 0; s < scale; s++) {
            int yy = y + gy * scale + s;
            if (yy >= 0 && yy < ui_height) {
                col[yy] = SCREEN_COLOR_BLACK;
            }
        }
    }
}


static uint32_t utf8_next(const unsigned char **text)
{
    const unsigned char *p = *text;
    if (!*p) return 0;
    uint32_t cp;
    if (p[0] < 0x80) { cp = p[0]; *text = p + 1; return cp; }
    if ((p[0] & 0xE0) == 0xC0 && p[1]) {
        cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F); *text = p + 2; return cp;
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        *text = p + 3; return cp;
    }
    if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
             ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        *text = p + 4; return cp;
    }
    *text = p + 1;
    return '?';
}

static int hanzi_index(uint32_t cp)
{
    int lo = 0, hi = (int)FONT_GB2312_COUNT - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        uint16_t value = k_gb2312_unicode[mid];
        if (value == cp) return mid;
        if (value < cp) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

static int mixed_text_width(const char *text, int scale)
{
    int width = 0;
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        width += ((cp < 0x80 ? FONT_W : 16) + 1) * scale;
    }
    return width > 0 ? width - scale : 0;
}

static bool hanzi_pixel(int index, int x, int y)
{
    if (index < 0 || x < 0 || x >= 16 || y < 0 || y >= 16) return false;
    uint8_t byte = k_gb2312_bitmap[index][y * 2 + x / 8];
    return (byte & (uint8_t)(0x80U >> (x & 7))) != 0;
}

static void draw_mixed_text_row(uint8_t *col, int x, int y, const char *text, int scale)
{
    if (!text || !*text || scale < 1) return;
    int total = mixed_text_width(text, scale);
    int cursor = (ui_width - total) / 2;
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const int gw = cp < 0x80 ? FONT_W : 16;
        const int gh = cp < 0x80 ? FONT_H : 16;
        if (x >= cursor && x < cursor + gw * scale) {
            int gx = (x - cursor) / scale;
            for (int gy = 0; gy < gh; ++gy) {
                bool on;
                if (cp < 0x80) {
                    on = glyph_pixel((char)cp, gx, gy);
                } else {
                    const int index = hanzi_index(cp);
                    if (index >= 0) {
                        on = hanzi_pixel(index, gx, gy);
                    } else if (cp == 0xFF0C) {
                        /* GB2312 glyph table omits this full-width comma. */
                        on = (gy == 10 && gx >= 8 && gx <= 10) ||
                             (gy == 11 && gx >= 7 && gx <= 9) ||
                             (gy == 12 && gx >= 6 && gx <= 8) ||
                             (gy == 13 && gx >= 5 && gx <= 6);
                    } else {
                        on = false;
                    }
                }
                if (!on) continue;
                for (int sy = 0; sy < scale; ++sy) {
                    int yy = y + gy * scale + sy;
                    if (yy >= 0 && yy < ui_height) col[yy] = SCREEN_COLOR_BLACK;
                }
            }
            return;
        }
        cursor += (gw + 1) * scale;
    }
}

static void draw_mixed_text_row_color(uint8_t *col, int x, int y, const char *text, int scale, uint8_t color)
{
    if (!text || !*text || scale < 1) return;
    int total = mixed_text_width(text, scale);
    int cursor = (ui_width - total) / 2;
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const int gw = cp < 0x80 ? FONT_W : 16;
        const int gh = cp < 0x80 ? FONT_H : 16;
        if (x >= cursor && x < cursor + gw * scale) {
            int gx = (x - cursor) / scale;
            for (int gy = 0; gy < gh; ++gy) {
                bool on;
                if (cp < 0x80) {
                    on = glyph_pixel((char)cp, gx, gy);
                } else {
                    const int index = hanzi_index(cp);
                    if (index >= 0) {
                        on = hanzi_pixel(index, gx, gy);
                    } else if (cp == 0xFF0C) {
                        /* GB2312 glyph table omits this full-width comma. */
                        on = (gy == 10 && gx >= 8 && gx <= 10) ||
                             (gy == 11 && gx >= 7 && gx <= 9) ||
                             (gy == 12 && gx >= 6 && gx <= 8) ||
                             (gy == 13 && gx >= 5 && gx <= 6);
                    } else {
                        on = false;
                    }
                }
                if (!on) continue;
                for (int sy = 0; sy < scale; ++sy) {
                    int yy = y + gy * scale + sy;
                    if (yy >= 0 && yy < ui_height) col[yy] = color;
                }
            }
            return;
        }
        cursor += (gw + 1) * scale;
    }
}


static void menu_name_short(const char *src, char *dst, size_t capacity, size_t max_chars)
{
    size_t used = 0, chars = 0;
    const unsigned char *p = (const unsigned char *)(src ? src : "");
    while (*p && chars < max_chars) {
        const unsigned char *start = p;
        (void)utf8_next(&p);
        size_t bytes = (size_t)(p - start);
        if (used + bytes + 4 >= capacity) break;
        memcpy(dst + used, start, bytes);
        used += bytes;
        ++chars;
    }
    if (*p && used + 4 < capacity) {
        memcpy(dst + used, "...", 4);
        used += 3;
    }
    dst[used] = 0;
}


static void draw_mixed_text_left_row(uint8_t *col, int x, int start_x,
                                        int y, const char *text, int scale)
{
    if (!text || !*text || scale < 1) return;
    int cursor = start_x;
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        const int gw = cp < 0x80 ? FONT_W : 16;
        const int gh = cp < 0x80 ? FONT_H : 16;
        if (x >= cursor && x < cursor + gw * scale) {
            const int gx = (x - cursor) / scale;
            for (int gy = 0; gy < gh; ++gy) {
                bool on;
                if (cp < 0x80) on = glyph_pixel((char)cp, gx, gy);
                else {
                    const int index = hanzi_index(cp);
                    if (index >= 0) on = hanzi_pixel(index, gx, gy);
                    else if (cp == 0xFF0C) {
                        on = (gy == 10 && gx >= 8 && gx <= 10) ||
                             (gy == 11 && gx >= 7 && gx <= 9) ||
                             (gy == 12 && gx >= 6 && gx <= 8) ||
                             (gy == 13 && gx >= 5 && gx <= 6);
                    } else on = false;
                }
                if (!on) continue;
                for (int sy = 0; sy < scale; ++sy) {
                    const int yy = y + gy * scale + sy;
                    if (yy >= 0 && yy < ui_height) col[yy] = SCREEN_COLOR_BLACK;
                }
            }
            return;
        }
        cursor += (gw + 1) * scale;
    }
}

static void draw_menu_triangle(uint8_t *col, int x, int center_x, int center_y, int size)
{
    const int left = center_x - size / 2;
    const int right = center_x + size / 2;
    if (x < left || x > right) return;
    const int half_height = right - x;
    for (int y = center_y - half_height; y <= center_y + half_height; ++y) {
        if (y >= 0 && y < ui_height) col[y] = SCREEN_COLOR_BLACK;
    }
}

static void draw_menu_triangle_color(uint8_t *col, int x, int center_x, int center_y, int size, uint8_t color)
{
    const int left = center_x - size / 2;
    const int right = center_x + size / 2;
    if (x < left || x > right) return;
    const int half_height = right - x;
    for (int y = center_y - half_height; y <= center_y + half_height; ++y) {
        if (y >= 0 && y < ui_height) col[y] = color;
    }
}

static void draw_menu_column(uint8_t *col, int x)
{
    memset(col, SCREEN_COLOR_WHITE, SCREEN_HEIGHT);

    /* Always paint the library first. Confirmation is a modal overlay on top. */
    draw_mixed_text_row(col, x, 68, "设备图片库", 2);
    if (s_menu_count == 0) {
        draw_mixed_text_row(col, x, 280, "图片库为空", 2);
    } else {
        for (size_t i = 0; i < s_menu_count; ++i) {
            char short_name[80], line[96];
            menu_name_short(s_menu_names[i], short_name, sizeof(short_name), 20);
            snprintf(line, sizeof(line), "%u. %s", (unsigned)(i + 1), short_name);
            const int text_scale = mixed_text_width(line, 2) <= ui_width - 72 ? 2 : 1;
            const int list_left = 58;
            draw_mixed_text_left_row(col, x, list_left, 190 + (int)i * 66, line, text_scale);
            if (i == s_menu_selected) {
                const int arrow_y = 190 + (text_scale == 2 ? 13 : 5) + (int)i * 66;
                draw_menu_triangle(col, x, list_left - 13, arrow_y, 12);
            }
        }
    }

    /* Side-button marker and concise operation hint, left aligned. */
    if (x >= 16 && x <= 22) {
        for (int y = 18; y <= 56; ++y) col[y] = SCREEN_COLOR_BLACK;
    }
    draw_mixed_text_left_row(col, x, 34, 29, "单击切换，双击执行", 1);

    if (!s_menu_confirm) return;

    /* Black modal panel; the library remains visible around it. */
    const int panel_left = 48;
    const int panel_right = ui_width - 48;
    const int panel_top = 210;
    const int panel_bottom = 535;
    if (x >= panel_left && x <= panel_right) {
        for (int y = panel_top; y <= panel_bottom; ++y) col[y] = SCREEN_COLOR_BLACK;
        if (x == panel_left || x == panel_right) {
            for (int y = panel_top; y <= panel_bottom; ++y) col[y] = SCREEN_COLOR_WHITE;
        }
    }
    if (x >= panel_left + 1 && x <= panel_right - 1) {
        col[panel_top] = SCREEN_COLOR_WHITE;
        col[panel_bottom] = SCREEN_COLOR_WHITE;
    }

    draw_mixed_text_row_color(col, x, 244, "确认显示", 2, SCREEN_COLOR_WHITE);
    if (s_menu_selected < s_menu_count) {
        char short_name[52];
        menu_name_short(s_menu_names[s_menu_selected], short_name, sizeof(short_name), 13);
        draw_mixed_text_row_color(col, x, 320, short_name, 1, SCREEN_COLOR_WHITE);
    }
    draw_mixed_text_row_color(col, x, 385, "确认", 2, SCREEN_COLOR_WHITE);
    draw_mixed_text_row_color(col, x, 455, "取消", 2, SCREEN_COLOR_WHITE);
    const int confirm_left = (ui_width - mixed_text_width("确认", 2)) / 2;
    const int cancel_left = (ui_width - mixed_text_width("取消", 2)) / 2;
    if (s_menu_yes) {
        draw_menu_triangle_color(col, x, confirm_left - 12, 405, 14, SCREEN_COLOR_WHITE);
    } else {
        draw_menu_triangle_color(col, x, cancel_left - 12, 475, 14, SCREEN_COLOR_WHITE);
    }
    draw_mixed_text_row_color(col, x, 500, "单击切换，双击执行", 1, SCREEN_COLOR_WHITE);
}

static uint8_t pixel_at(const qr_stream_t *s, int x, int y)
{
    int qr_pix = s->qr_size * s->scale;
    if (x >= s->origin_x && x < s->origin_x + qr_pix &&
        y >= s->origin_y && y < s->origin_y + qr_pix) {
        int mx = (x - s->origin_x) / s->scale;
        int my = (y - s->origin_y) / s->scale;
        if (s->modules[my * s->qr_size + mx]) {
            return SCREEN_COLOR_BLACK;
        }
    }
    return SCREEN_COLOR_WHITE;
}

static void paint_column(qr_stream_t *s, int x)
{
    memset(s->col, SCREEN_COLOR_WHITE, SCREEN_HEIGHT);
    if (s_menu_mode) {
        draw_menu_column(s->col, x);
        return;
    }
    if (s->qr_size == 0) {
        draw_text_row(s->col, x, 240, "ready to setup", 4);
        draw_text_row(s->col, x, 340, "WiFi AP OPEN", 4);
        draw_text_row(s->col, x, 400, s->url, 3);
        return;
    }
    for (int y = 0; y < ui_height; y++) {
        s->col[y] = pixel_at(s, x, y);
    }
    if (s->title) {
        draw_text_row(s->col, x, 36, s->title, 3);
    }
    if (s->url) {
        draw_text_row(s->col, x, ui_height - 70, s->url, 2);
    }
}

static uint8_t qr_pair_byte(qr_stream_t *s, size_t pixel_index)
{
    int x = (int)(pixel_index / (SCREEN_HEIGHT / 2));
    int byte_in_col = (int)(pixel_index % (SCREEN_HEIGHT / 2));
    int y0 = byte_in_col * 2;
    /* 与网页 packIdsMirrored 一致：列优先写入时对 X 做镜像 */
    int xr, yr;
    screen_rotation_source_xy(ui_rotation, SCREEN_WIDTH-1-x, y0, &xr, &yr);
    if(xr!=s->last_x){paint_column(s,xr);s->last_x=xr;}
    uint8_t hi=s->col[yr];
    screen_rotation_source_xy(ui_rotation, SCREEN_WIDTH-1-x, y0+1, &xr, &yr);
    if(xr!=s->last_x){paint_column(s,xr);s->last_x=xr;}
    return (uint8_t)((hi<<4)|s->col[yr]);
}


/* MonoFast source order is 480 rows x 720 pixels. The UI coordinate system is
 * 480x720; x is the outer row and y is the inner pixel, matching panel RAM. */
static esp_err_t qr_mono_read_cb(void *context, uint8_t *buffer,
                                 size_t capacity, size_t *received)
{
    qr_stream_t *s = context;
    if (!s || !buffer || !received) return ESP_ERR_INVALID_ARG;
    const size_t remaining = SCREEN_MONO_FRAME_BYTES - s->sent;
    const size_t count = remaining < capacity ? remaining : capacity;
    for (size_t i = 0; i < count; ++i) {
        uint8_t packed = 0;
        for (int bit = 0; bit < 8; ++bit) {
            const size_t pixel = (s->sent + i) * 8U + (size_t)bit;
            const int x = (int)(pixel / SCREEN_HEIGHT);
            const int y = (int)(pixel % SCREEN_HEIGHT);
            int xr, yr;
            screen_rotation_source_xy(ui_rotation, SCREEN_WIDTH - 1 - x, y, &xr, &yr);
            if (xr != s->last_x) {
                paint_column(s, xr);
                s->last_x = xr;
            }
            if (s->col[yr] == SCREEN_COLOR_BLACK) packed |= (uint8_t)(0x80U >> bit);
        }
        buffer[i] = packed;
    }
    s->sent += count;
    *received = count;
    return ESP_OK;
}

static esp_err_t qr_read_cb(void *context, uint8_t *buffer, size_t capacity, size_t *received)
{
    qr_stream_t *s = context;
    size_t need = SCREEN_FRAME_BYTES - s->sent;
    size_t n = need > capacity ? capacity : need;
    for (size_t i = 0; i < n; ++i) {
        buffer[i] = qr_pair_byte(s, s->sent + i);
    }

    s->sent += n;
    *received = n;
    return ESP_OK;
}

esp_err_t screen_ui_show_link_qr(const char *title, const char *url)
{
    int qr_size = 0;
    s_menu_mode = false;

    if (url == NULL || url[0] == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    ui_rotation = screen_rotation_get();
    screen_rotation_size(ui_rotation, &ui_width, &ui_height);
    memset(&s_stream, 0, sizeof(s_stream));
    if (!qrcode_encode(url, s_stream.modules, (int)sizeof(s_stream.modules), &qr_size)) {
        ESP_LOGE(TAG, "QR encode failed for %s", url);
        return ESP_FAIL;
    }

    int quiet = qr_size + 8;
    int scale = (ui_width < ui_height ? ui_width : ui_height) / quiet;
    if (scale < 2) {
        scale = 2;
    }
    if (scale > 12) {
        scale = 12;
    }

    s_stream.qr_size = qr_size;
    s_stream.scale = scale;
    s_stream.origin_x = (ui_width - qr_size * scale) / 2;
    s_stream.origin_y = (ui_height - qr_size * scale) / 2 - 10;
    snprintf(saved_title, sizeof(saved_title), "%s", title ? title : "");
    s_stream.title = saved_title;
    snprintf(saved_url, sizeof(saved_url), "%s", url);
    s_stream.url = saved_url;
    s_stream.sent = 0;
    s_stream.last_x = -1;

    ESP_LOGI(TAG, "QR %s  modules=%d scale=%d", url, qr_size, scale);
    screen_rotation_note_external();
    esp_err_t err = screen_driver_show_stream(qr_read_cb, &s_stream);

    if (err == ESP_OK) screen_rotation_note_ui();
    return err;
}

esp_err_t screen_ui_show_setup(const char *url)
{
    s_menu_mode = false;
    if (url == NULL || url[0] == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    ui_rotation = screen_rotation_get();
    screen_rotation_size(ui_rotation, &ui_width, &ui_height);
    memset(&s_stream, 0, sizeof(s_stream));
    snprintf(saved_url, sizeof(saved_url), "%s", url);
    s_stream.url = saved_url;
    s_stream.last_x = -1;
    ESP_LOGI(TAG, "setup text %s", url);
    screen_rotation_note_external();
    esp_err_t err = screen_driver_show_stream(qr_read_cb, &s_stream);

    if (err == ESP_OK) screen_rotation_note_ui();
    return err;
}

esp_err_t screen_ui_redraw_rotation(unsigned rotation)
{
    ui_rotation = rotation;
    screen_rotation_size(rotation, &ui_width, &ui_height);
    s_stream.origin_x = (ui_width - s_stream.qr_size * s_stream.scale) / 2;
    s_stream.origin_y = (ui_height - s_stream.qr_size * s_stream.scale) / 2 - 10;
    s_stream.sent = 0;
    s_stream.last_x = -1;
    return screen_driver_show_stream(qr_read_cb, &s_stream);
}


esp_err_t screen_ui_show_image_menu(const char *const *names, size_t count,
                                    size_t selected, bool confirm, bool confirm_yes)
{
    if (count > 5 || (count && !names) || (count && selected >= count)) return ESP_ERR_INVALID_ARG;
    s_menu_mode = true;
    s_menu_confirm = confirm;
    s_menu_yes = confirm_yes;
    s_menu_count = count;
    s_menu_selected = selected;
    memset(s_menu_names, 0, sizeof(s_menu_names));
    for (size_t i = 0; i < count; ++i) {
        snprintf(s_menu_names[i], sizeof(s_menu_names[i]), "%s", names[i] ? names[i] : "image");
    }
    ui_rotation = screen_rotation_get();
    screen_rotation_size(ui_rotation, &ui_width, &ui_height);
    memset(&s_stream, 0, sizeof(s_stream));
    s_stream.last_x = -1;
    s_stream.title = NULL;
    s_stream.url = NULL;
    s_stream.sent = 0;
    return screen_driver_show_mono_stream(qr_mono_read_cb, &s_stream);
}
