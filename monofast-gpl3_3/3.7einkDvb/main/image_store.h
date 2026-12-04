#ifndef IMAGE_STORE_H
#define IMAGE_STORE_H

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IMAGE_STORE_MAX_IMAGES 5
#define IMAGE_STORE_NAME_MAX  95

typedef struct {
    unsigned slot;
    uint32_t sequence;
    uint32_t checksum;
    char name[IMAGE_STORE_NAME_MAX + 1];
} image_store_info_t;

typedef struct {
    unsigned slot;
    size_t written;
    uint32_t checksum;
    char name[IMAGE_STORE_NAME_MAX + 1];
    bool active;
} image_store_writer_t;

esp_err_t image_store_init(void);
size_t image_store_count(void);
bool image_store_busy(void);
esp_err_t image_store_get_info(unsigned slot, image_store_info_t *info);
esp_err_t image_store_begin(image_store_writer_t *writer, const char *name);
esp_err_t image_store_write(image_store_writer_t *writer, const void *data, size_t length);
esp_err_t image_store_finish(image_store_writer_t *writer, uint32_t expected_checksum,
                             image_store_info_t *saved);
void image_store_abort(image_store_writer_t *writer);
esp_err_t image_store_read(unsigned slot, size_t offset, void *data, size_t length);
esp_err_t image_store_delete(unsigned slot);
esp_err_t image_store_rename(unsigned slot, const char *name);
esp_err_t image_store_set_selected(unsigned slot);
int image_store_get_selected(void);

#endif
