#include "image_store.h"

#include "esp_partition.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "screen_driver.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "image_store";

#define STORE_PARTITION_LABEL "image_cache"
#define STORE_PARTITION_SUBTYPE 0x40
#define STORE_SECTOR_BYTES 4096U
#define STORE_SLOT_SECTORS 44U
#define STORE_SLOT_BYTES (STORE_SECTOR_BYTES * STORE_SLOT_SECTORS)
#define STORE_DATA_OFFSET STORE_SECTOR_BYTES
#define STORE_DATA_SECTORS 43U
#define STORE_MAGIC 0x36495045U /* EPI6 */
#define STORE_VERSION 1U
#define STORE_NVS_NS "imglib"
#define STORE_NVS_SELECTED "selected"

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t name_length;
    uint32_t frame_bytes;
    uint32_t checksum;
    uint32_t sequence;
    char name[IMAGE_STORE_NAME_MAX + 1];
    uint8_t reserved[128U - 20U - (IMAGE_STORE_NAME_MAX + 1U)];
} store_header_t;

_Static_assert(sizeof(store_header_t) == 128U, "image header must be 128 bytes");
_Static_assert((SCREEN_FRAME_BYTES & 3U) == 0, "frame writes must be 4-byte aligned");
_Static_assert(STORE_DATA_SECTORS * STORE_SECTOR_BYTES >= SCREEN_FRAME_BYTES, "image slot too small");

static const esp_partition_t *s_partition;
static SemaphoreHandle_t s_lock;
static uint32_t s_next_sequence = 1;
static volatile bool s_writer_active;

static size_t slot_offset(unsigned slot)
{
    return (size_t)slot * STORE_SLOT_BYTES;
}

static bool valid_slot(unsigned slot)
{
    return slot < IMAGE_STORE_MAX_IMAGES && s_partition != NULL;
}

static esp_err_t read_header_locked(unsigned slot, store_header_t *header)
{
    if (!valid_slot(slot) || !header) return ESP_ERR_INVALID_ARG;
    esp_err_t err = esp_partition_read(s_partition, slot_offset(slot), header, sizeof(*header));
    if (err != ESP_OK) return err;
    if (header->magic != STORE_MAGIC || header->version != STORE_VERSION ||
        header->frame_bytes != SCREEN_FRAME_BYTES || header->name_length == 0 ||
        header->name_length > IMAGE_STORE_NAME_MAX ||
        header->name[header->name_length] != '\0') {
        return ESP_ERR_NOT_FOUND;
    }
    return ESP_OK;
}

static esp_err_t nvs_write_selected(int slot)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(STORE_NVS_NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    if (slot < 0) err = nvs_erase_key(nvs, STORE_NVS_SELECTED);
    else err = nvs_set_u8(nvs, STORE_NVS_SELECTED, (uint8_t)slot);
    if (err == ESP_ERR_NVS_NOT_FOUND && slot < 0) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t image_store_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) return ESP_ERR_NO_MEM;
    }
    s_partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
        (esp_partition_subtype_t)STORE_PARTITION_SUBTYPE, STORE_PARTITION_LABEL);
    if (!s_partition || s_partition->size < IMAGE_STORE_MAX_IMAGES * STORE_SLOT_BYTES) {
        s_partition = NULL;
        ESP_LOGE(TAG, "image_cache partition missing or too small for %u images",
                 IMAGE_STORE_MAX_IMAGES);
        return ESP_ERR_NOT_FOUND;
    }

    uint32_t max_sequence = 0;
    for (unsigned i = 0; i < IMAGE_STORE_MAX_IMAGES; ++i) {
        store_header_t header;
        if (read_header_locked(i, &header) == ESP_OK && header.sequence > max_sequence) {
            max_sequence = header.sequence;
        }
    }
    s_next_sequence = max_sequence + 1U;
    if (s_next_sequence == 0) s_next_sequence = 1;
    ESP_LOGI(TAG, "internal Flash image library ready: %u slots, %u bytes/slot, frame=%u bytes",
             IMAGE_STORE_MAX_IMAGES, (unsigned)STORE_SLOT_BYTES, (unsigned)SCREEN_FRAME_BYTES);
    return ESP_OK;
}

bool image_store_busy(void)
{
    return __atomic_load_n(&s_writer_active, __ATOMIC_ACQUIRE);
}

size_t image_store_count(void)
{
    if (!s_lock || !s_partition) return 0;
    size_t count = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (unsigned i = 0; i < IMAGE_STORE_MAX_IMAGES; ++i) {
        store_header_t header;
        if (read_header_locked(i, &header) == ESP_OK) ++count;
    }
    xSemaphoreGive(s_lock);
    return count;
}

static void image_name_key(unsigned slot, char key[8])
{
    (void)snprintf(key, 8, "name%u", slot);
}

static esp_err_t nvs_erase_image_name(unsigned slot)
{
    char key[8];
    image_name_key(slot, key);
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(STORE_NVS_NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_erase_key(nvs, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t image_store_get_info(unsigned slot, image_store_info_t *info)
{
    if (!info || !valid_slot(slot) || !s_lock) return ESP_ERR_INVALID_ARG;
    store_header_t header;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = read_header_locked(slot, &header);
    if (err == ESP_OK) {
        memset(info, 0, sizeof(*info));
        info->slot = slot;
        info->sequence = header.sequence;
        info->checksum = header.checksum;
        memcpy(info->name, header.name, sizeof(info->name));
        info->name[IMAGE_STORE_NAME_MAX] = '\0';
        char key[8];
        image_name_key(slot, key);
        nvs_handle_t nvs;
        if (nvs_open(STORE_NVS_NS, NVS_READONLY, &nvs) == ESP_OK) {
            size_t name_size = sizeof(info->name);
            if (nvs_get_str(nvs, key, info->name, &name_size) != ESP_OK) {
                memcpy(info->name, header.name, sizeof(info->name));
                info->name[IMAGE_STORE_NAME_MAX] = '\0';
            }
            nvs_close(nvs);
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

static void sanitize_name(char out[IMAGE_STORE_NAME_MAX + 1], const char *name)
{
    size_t used = 0;
    if (name) {
        while (*name && used < IMAGE_STORE_NAME_MAX) {
            unsigned char ch = (unsigned char)*name++;
            if (ch < 0x20 || ch == 0x7f || ch == '/' || ch == '\\') continue;
            out[used++] = (char)ch;
        }
    }
    while (used && (out[used - 1] == ' ' || out[used - 1] == '.')) --used;
    if (!used) {
        memcpy(out, "image.otp6", 11);
        used = 10;
    }
    out[used] = '\0';
}

esp_err_t image_store_begin(image_store_writer_t *writer, const char *name)
{
    if (!writer || !s_lock || !s_partition) return ESP_ERR_INVALID_STATE;
    memset(writer, 0, sizeof(*writer));
    xSemaphoreTake(s_lock, portMAX_DELAY);

    int target = -1;
    for (unsigned i = 0; i < IMAGE_STORE_MAX_IMAGES; ++i) {
        store_header_t header;
        esp_err_t check = read_header_locked(i, &header);
        if (check == ESP_ERR_NOT_FOUND) {
            target = (int)i;
            break;
        }
        if (check != ESP_OK) {
            xSemaphoreGive(s_lock);
            return check;
        }
    }
    if (target < 0) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NO_MEM; /* Full: require explicit delete, never silently overwrite. */
    }

    /* A reused slot must not inherit an old display-name override. */
    esp_err_t err = nvs_erase_image_name((unsigned)target);
    if (err != ESP_OK) {
        xSemaphoreGive(s_lock);
        return err;
    }
    /* Mark the writer busy before erasing: the PMIC task must not power down
     * while the 44-sector slot erase is in progress. */
    __atomic_store_n(&s_writer_active, true, __ATOMIC_RELEASE);
    err = esp_partition_erase_range(s_partition, slot_offset((unsigned)target), STORE_SLOT_BYTES);
    if (err != ESP_OK) {
        __atomic_store_n(&s_writer_active, false, __ATOMIC_RELEASE);
        xSemaphoreGive(s_lock);
        return err;
    }
    writer->slot = (unsigned)target;
    writer->checksum = 2166136261U;
    sanitize_name(writer->name, name);
    writer->active = true;
    return ESP_OK; /* writer holds s_lock until finish/abort */
}

esp_err_t image_store_write(image_store_writer_t *writer, const void *data, size_t length)
{
    if (!writer || !writer->active || !data || !length ||
        (length & 3U) != 0 || writer->written + length > SCREEN_FRAME_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t offset = slot_offset(writer->slot) + STORE_DATA_OFFSET + writer->written;
    esp_err_t err = esp_partition_write(s_partition, offset, data, length);
    if (err != ESP_OK) return err;
    const uint8_t *bytes = data;
    for (size_t i = 0; i < length; ++i) writer->checksum = (writer->checksum ^ bytes[i]) * 16777619U;
    writer->written += length;
    return ESP_OK;
}

esp_err_t image_store_finish(image_store_writer_t *writer, uint32_t expected_checksum,
                             image_store_info_t *saved)
{
    if (!writer || !writer->active) return ESP_ERR_INVALID_ARG;
    esp_err_t err = ESP_OK;
    if (writer->written != SCREEN_FRAME_BYTES || writer->checksum != expected_checksum) {
        err = ESP_ERR_INVALID_CRC;
    } else {
        store_header_t header;
        memset(&header, 0xFF, sizeof(header));
        header.magic = STORE_MAGIC;
        header.version = STORE_VERSION;
        header.name_length = (uint16_t)strlen(writer->name);
        header.frame_bytes = SCREEN_FRAME_BYTES;
        header.checksum = writer->checksum;
        header.sequence = s_next_sequence++;
        if (s_next_sequence == 0) s_next_sequence = 1;
        memcpy(header.name, writer->name, header.name_length + 1U);
        err = esp_partition_write(s_partition, slot_offset(writer->slot), &header, sizeof(header));
        if (err == ESP_OK && saved) {
            saved->slot = writer->slot;
            saved->sequence = header.sequence;
            saved->checksum = header.checksum;
            memcpy(saved->name, writer->name, sizeof(saved->name));
        }
    }
    writer->active = false;
    __atomic_store_n(&s_writer_active, false, __ATOMIC_RELEASE);
    xSemaphoreGive(s_lock);
    return err;
}

void image_store_abort(image_store_writer_t *writer)
{
    if (writer && writer->active) {
        writer->active = false;
        __atomic_store_n(&s_writer_active, false, __ATOMIC_RELEASE);
        xSemaphoreGive(s_lock);
    }
}

esp_err_t image_store_read(unsigned slot, size_t offset, void *data, size_t length)
{
    if (!valid_slot(slot) || !data || offset > SCREEN_FRAME_BYTES ||
        length > SCREEN_FRAME_BYTES - offset || !s_lock) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    store_header_t header;
    esp_err_t err = read_header_locked(slot, &header);
    if (err == ESP_OK) {
        err = esp_partition_read(s_partition,
            slot_offset(slot) + STORE_DATA_OFFSET + offset, data, length);
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t image_store_delete(unsigned slot)
{
    if (!valid_slot(slot) || !s_lock) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    store_header_t header;
    esp_err_t err = read_header_locked(slot, &header);
    if (err == ESP_OK) {
        __atomic_store_n(&s_writer_active, true, __ATOMIC_RELEASE);
        err = esp_partition_erase_range(s_partition, slot_offset(slot), STORE_SLOT_BYTES);
        __atomic_store_n(&s_writer_active, false, __ATOMIC_RELEASE);
    }
    xSemaphoreGive(s_lock);
    if (err == ESP_OK) {
        esp_err_t name_err = nvs_erase_image_name(slot);
        if (name_err != ESP_OK) err = name_err;
    }
    if (err == ESP_OK && image_store_get_selected() == (int)slot) {
        (void)nvs_write_selected(-1);
    }
    return err;
}

esp_err_t image_store_rename(unsigned slot, const char *name)
{
    if (!valid_slot(slot) || !s_lock || !name || !name[0]) return ESP_ERR_INVALID_ARG;
    char clean[IMAGE_STORE_NAME_MAX + 1] = {0};
    sanitize_name(clean, name);
    if (!clean[0]) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    store_header_t header;
    esp_err_t err = read_header_locked(slot, &header);
    if (err == ESP_OK) {
        char key[8];
        image_name_key(slot, key);
        nvs_handle_t nvs;
        err = nvs_open(STORE_NVS_NS, NVS_READWRITE, &nvs);
        if (err == ESP_OK) {
            err = nvs_set_str(nvs, key, clean);
            if (err == ESP_OK) err = nvs_commit(nvs);
            nvs_close(nvs);
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t image_store_set_selected(unsigned slot)
{
    image_store_info_t info;
    if (image_store_get_info(slot, &info) != ESP_OK) return ESP_ERR_NOT_FOUND;
    return nvs_write_selected((int)slot);
}

int image_store_get_selected(void)
{
    nvs_handle_t nvs;
    uint8_t slot = 0xFF;
    if (nvs_open(STORE_NVS_NS, NVS_READONLY, &nvs) != ESP_OK) return -1;
    esp_err_t err = nvs_get_u8(nvs, STORE_NVS_SELECTED, &slot);
    nvs_close(nvs);
    if (err != ESP_OK || slot >= IMAGE_STORE_MAX_IMAGES) return -1;
    image_store_info_t info;
    return image_store_get_info(slot, &info) == ESP_OK ? (int)slot : -1;
}
