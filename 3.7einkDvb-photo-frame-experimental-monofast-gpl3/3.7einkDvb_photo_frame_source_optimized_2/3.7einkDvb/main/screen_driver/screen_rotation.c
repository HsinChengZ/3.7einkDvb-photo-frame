/*
 * Photo-frame build: runtime rotation and the original two-slot display cache
 * are intentionally disabled. The image library exclusively owns image_cache.
 * The small geometry helpers remain for the fixed-orientation QR renderer and
 * the legacy web frame contract.
 */
#include "screen_rotation.h"
#include "pin_map.h"
#include "screen_driver.h"

unsigned screen_rotation_get(void) { return EINK_ROTATION; }
uint32_t screen_rotation_epoch(void) { return 1U; }
bool screen_rotation_busy(void) { return false; }
bool screen_rotation_matches(uint32_t epoch) { return epoch == 1U; }

void screen_rotation_lock(void) { }
void screen_rotation_unlock(void) { }

void screen_rotation_size(unsigned rotation, int *width, int *height)
{
    if (!width || !height) return;
    *width = (rotation == 90U || rotation == 270U) ? SCREEN_HEIGHT : SCREEN_WIDTH;
    *height = (rotation == 90U || rotation == 270U) ? SCREEN_WIDTH : SCREEN_HEIGHT;
}

void screen_rotation_source_xy(unsigned rotation, int px, int py, int *x, int *y)
{
    if (!x || !y) return;
    switch (rotation) {
    case 90U:  *x = py; *y = SCREEN_WIDTH - 1 - px; break;
    case 180U: *x = SCREEN_WIDTH - 1 - px; *y = SCREEN_HEIGHT - 1 - py; break;
    case 270U: *x = SCREEN_HEIGHT - 1 - py; *y = px; break;
    default:   *x = px; *y = py; break;
    }
}

void screen_rotation_panel_xy(unsigned rotation, int x, int y, int *px, int *py)
{
    if (!px || !py) return;
    switch (rotation) {
    case 90U:  *px = SCREEN_WIDTH - 1 - y; *py = x; break;
    case 180U: *px = SCREEN_WIDTH - 1 - x; *py = SCREEN_HEIGHT - 1 - y; break;
    case 270U: *px = y; *py = SCREEN_HEIGHT - 1 - x; break;
    default:   *px = x; *py = y; break;
    }
}

esp_err_t screen_rotation_init(void) { return ESP_OK; }
esp_err_t screen_rotation_capture_begin(screen_cache_kind_t kind, const uint8_t blank[3])
{ (void)kind; (void)blank; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t screen_rotation_window_begin(uint16_t x, uint16_t y, uint16_t width,
    uint16_t height, uint32_t display_generation, const uint8_t blank[3])
{
    (void)x; (void)y; (void)width; (void)height;
    (void)display_generation; (void)blank;
    return ESP_ERR_NOT_SUPPORTED;
}
uint32_t screen_rotation_source_generation(void) { return 0U; }
esp_err_t screen_rotation_capture_write(size_t offset, const uint8_t *data, size_t length)
{ (void)offset; (void)data; (void)length; return ESP_ERR_NOT_SUPPORTED; }
void screen_rotation_capture_end(bool success, uint32_t display_generation)
{ (void)success; (void)display_generation; }
void screen_rotation_invalidate(void) { }
void screen_rotation_note_ui(void) { }
void screen_rotation_note_external(void) { }
void screen_rotation_note_blank(void) { }
bool screen_rotation_hidden(void) { return false; }
esp_err_t screen_rotation_toggle_blank(void) { return ESP_ERR_NOT_SUPPORTED; }
