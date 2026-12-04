#include "board.h"
#include "axp2101.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "pin_map.h"
#include "screen_driver.h"
#include "screen_ui.h"
#include "screen_rotation.h"
#include "web_server.h"
#include "wifi_mgr.h"
#include "image_store.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "photo_frame";
static TaskHandle_t s_screen_task;
static int64_t s_last_activity_us;
static portMUX_TYPE s_activity_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_local_display_busy;
static volatile bool s_menu_open;

/* Used by the web image-library endpoint to avoid erasing a slot while a
 * local menu/startup display or an asynchronous web refresh is reading it. */
bool main_display_busy(void)
{
    return s_local_display_busy || s_menu_open || web_server_screen_busy();
}

#define SCREEN_EVENT_NETWORK  (1u << 0)
#define SCREEN_EVENT_PMIC_IRQ (1u << 1)
#define BOOT_DEBOUNCE_MS      30U
#define BOOT_DOUBLE_MS        380U
#define BOOT_LONG_MS          1000U
#define POWER_CONFIRM_MS      5000U
#define POWER_ARM_TIMEOUT_MS  30000U
#define INACTIVITY_TIMEOUT_US (300LL * 1000000LL)

static void IRAM_ATTR pmic_irq_handler(void *arg)
{
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR((TaskHandle_t)arg, SCREEN_EVENT_PMIC_IRQ, eSetBits, &woken);
    if (woken) portYIELD_FROM_ISR();
}

void main_note_activity(void)
{
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_activity_lock);
    s_last_activity_us = now;
    portEXIT_CRITICAL(&s_activity_lock);
}

static esp_err_t setup_pmic_irq(void)
{
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    err = gpio_set_intr_type(pmic_irq, GPIO_INTR_NEGEDGE);
    if (err != ESP_OK) return err;
    err = gpio_isr_handler_add(pmic_irq, pmic_irq_handler, xTaskGetCurrentTaskHandle());
    if (err != ESP_OK) return err;
    err = axp2101_pwron_init();
    if (err != ESP_OK) {
        (void)gpio_isr_handler_remove(pmic_irq);
        return err;
    }
    if (gpio_get_level(pmic_irq) == 0) {
        xTaskNotify(xTaskGetCurrentTaskHandle(), SCREEN_EVENT_PMIC_IRQ, eSetBits);
    }
    ESP_LOGI(TAG, "AXP2101 PWRON IRQ ready on GPIO%d", (int)pmic_irq);
    return ESP_OK;
}

static esp_err_t setup_boot_button(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << IMAGE_MENU_BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&cfg);
}

typedef struct {
    unsigned slot;
    size_t sent;
} stored_image_stream_t;

static esp_err_t stored_image_read(void *context, uint8_t *buffer,
                                   size_t capacity, size_t *received)
{
    stored_image_stream_t *stream = context;
    if (!stream || !buffer || !received) return ESP_ERR_INVALID_ARG;
    if (stream->sent >= SCREEN_FRAME_BYTES) {
        *received = 0;
        return ESP_OK;
    }
    size_t amount = SCREEN_FRAME_BYTES - stream->sent;
    if (amount > capacity) amount = capacity;
    esp_err_t err = image_store_read(stream->slot, stream->sent, buffer, amount);
    if (err == ESP_OK) {
        stream->sent += amount;
        *received = amount;
    }
    return err;
}

static esp_err_t show_stored_image(unsigned slot)
{
    stored_image_stream_t stream = { .slot = slot, .sent = 0 };
    image_store_info_t info;
    esp_err_t err = image_store_get_info(slot, &info);
    if (err != ESP_OK) return err;
    ESP_LOGI(TAG, "display image slot=%u name=%s", slot, info.name);
    s_local_display_busy = true;
    err = screen_driver_show_stream(stored_image_read, &stream);
    s_local_display_busy = false;
    if (err == ESP_OK) err = image_store_set_selected(slot);
    if (err == ESP_OK) main_note_activity();
    return err;
}

static void show_network_page(void)
{
    if (image_store_count() != 0 || s_menu_open) return;
    char url[48];
    wifi_mgr_service_url(url, sizeof(url));
    const bool connected = wifi_mgr_is_sta_up();
    ESP_LOGI(TAG, "screen %s  %s", connected ? "LAN QR" : "setup page", url);
    s_local_display_busy = true;
    esp_err_t err = connected ? screen_ui_show_link_qr("Scan to upload", url)
                              : screen_ui_show_setup(url);
    s_local_display_busy = false;
    if (err != ESP_OK) ESP_LOGE(TAG, "network page failed: %s", esp_err_to_name(err));
}

static int find_first_image(void)
{
    for (unsigned slot = 0; slot < IMAGE_STORE_MAX_IMAGES; ++slot) {
        image_store_info_t info;
        if (image_store_get_info(slot, &info) == ESP_OK) return (int)slot;
    }
    return -1;
}

static void show_startup_content(void)
{
    int slot = image_store_get_selected();
    if (slot < 0) slot = find_first_image();
    if (slot >= 0) {
        esp_err_t err = show_stored_image((unsigned)slot);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "restore image failed: %s", esp_err_to_name(err));
            show_network_page();
        }
    } else {
        show_network_page();
    }
}

typedef enum {
    MENU_CLOSED,
    MENU_LIST,
    MENU_CONFIRM,
} menu_state_t;

typedef struct {
    menu_state_t state;
    unsigned slots[IMAGE_STORE_MAX_IMAGES];
    char names[IMAGE_STORE_MAX_IMAGES][IMAGE_STORE_NAME_MAX + 1];
    size_t count;
    size_t selected;
    bool confirm_yes;
} image_menu_t;

static image_menu_t s_menu;

static bool wait_for_display_idle(void)
{
    for (unsigned i = 0; i < 2600; ++i) {
        if (!web_server_screen_busy()) return true;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return false;
}

static void menu_load(void)
{
    memset(&s_menu, 0, sizeof(s_menu));
    int selected_slot = image_store_get_selected();
    for (unsigned slot = 0; slot < IMAGE_STORE_MAX_IMAGES; ++slot) {
        image_store_info_t info;
        if (image_store_get_info(slot, &info) != ESP_OK) continue;
        s_menu.slots[s_menu.count] = slot;
        snprintf(s_menu.names[s_menu.count], sizeof(s_menu.names[0]), "%s", info.name);
        if ((int)slot == selected_slot) s_menu.selected = s_menu.count;
        ++s_menu.count;
    }
    s_menu.state = MENU_LIST;
}

static void menu_draw(void)
{
    if (!wait_for_display_idle()) {
        ESP_LOGW(TAG, "display remained busy; skip menu redraw");
        return;
    }
    const char *names[IMAGE_STORE_MAX_IMAGES] = {0};
    for (size_t i = 0; i < s_menu.count; ++i) names[i] = s_menu.names[i];
    const bool confirm = s_menu.state == MENU_CONFIRM;
    s_local_display_busy = true;
    esp_err_t err = screen_ui_show_image_menu(names, s_menu.count,
        s_menu.count ? s_menu.selected : 0, confirm, s_menu.confirm_yes);
    s_local_display_busy = false;
    if (err != ESP_OK) ESP_LOGE(TAG, "menu refresh failed: %s", esp_err_to_name(err));
}

static void menu_close_restore(void)
{
    s_menu.state = MENU_CLOSED;
    s_menu_open = false;
    int slot = image_store_get_selected();
    if (slot < 0) slot = find_first_image();
    if (slot >= 0) {
        if (!wait_for_display_idle()) return;
        esp_err_t err = show_stored_image((unsigned)slot);
        if (err != ESP_OK) ESP_LOGE(TAG, "restore photo failed: %s", esp_err_to_name(err));
    } else {
        show_network_page();
    }
}

static void menu_open(void)
{
    menu_load();
    s_menu_open = true;
    if (s_menu.count == 0) {
        ESP_LOGI(TAG, "image menu opened; library empty");
    } else {
        ESP_LOGI(TAG, "image menu opened: %u images", (unsigned)s_menu.count);
    }
    menu_draw();
}

static void menu_single_click(void)
{
    if (s_menu.state == MENU_LIST) {
        /* Browsing updates the selected index, then redraws the mono menu marker. */
        if (s_menu.count) s_menu.selected = (s_menu.selected + 1U) % s_menu.count;
        ESP_LOGI(TAG, "image menu selection: %u/%u (MonoFast redraw)",
                 (unsigned)(s_menu.selected + 1U), (unsigned)s_menu.count);
        menu_draw();
    } else if (s_menu.state == MENU_CONFIRM) {
        /* Confirmation choice toggles and redraws the mono menu marker. */
        s_menu.confirm_yes = !s_menu.confirm_yes;
        ESP_LOGI(TAG, "image menu confirm choice: %s (MonoFast redraw)",
                 s_menu.confirm_yes ? "yes" : "cancel");
        menu_draw();
    }
}

static void menu_long_press(void)
{
    if (s_menu.state == MENU_LIST && s_menu.count) {
        /* Long-press browsing moves the selected index and redraws the mono marker. */
        s_menu.selected = (s_menu.selected + s_menu.count - 1U) % s_menu.count;
        ESP_LOGI(TAG, "image menu selection: %u/%u (MonoFast redraw)",
                 (unsigned)(s_menu.selected + 1U), (unsigned)s_menu.count);
        menu_draw();
    }
}

static void menu_double_click(void)
{
    if (s_menu.state == MENU_CLOSED) {
        menu_open();
        return;
    }
    if (s_menu.state == MENU_LIST) {
        if (!s_menu.count) {
            menu_close_restore();
            return;
        }
        s_menu.state = MENU_CONFIRM;
        s_menu.confirm_yes = true;
        menu_draw();
        return;
    }
    if (s_menu.state == MENU_CONFIRM) {
        if (s_menu.confirm_yes && s_menu.selected < s_menu.count) {
            unsigned slot = s_menu.slots[s_menu.selected];
            s_menu.state = MENU_CLOSED;
            s_menu_open = false;
            if (wait_for_display_idle()) {
                esp_err_t err = show_stored_image(slot);
                if (err != ESP_OK) ESP_LOGE(TAG, "selected photo display failed: %s", esp_err_to_name(err));
            }
        } else {
            /* Cancel returns to the library list and keeps the current selection. */
            s_menu.state = MENU_LIST;
            menu_draw();
        }
    }
}

static void handle_boot_button(void)
{
    static int raw_level = 1;
    static int stable_level = 1;
    static int64_t raw_changed_ms;
    static int64_t pressed_since_ms;
    static int64_t last_click_ms;
    static bool long_handled;
    static bool click_pending;

    const int64_t now_ms = esp_timer_get_time() / 1000;
    int level = gpio_get_level(IMAGE_MENU_BUTTON);
    if (level != raw_level) {
        raw_level = level;
        raw_changed_ms = now_ms;
    }
    if (raw_level != stable_level && now_ms - raw_changed_ms >= BOOT_DEBOUNCE_MS) {
        stable_level = raw_level;
        if (stable_level == IMAGE_MENU_BUTTON_ACTIVE_LEVEL) {
            pressed_since_ms = now_ms;
            long_handled = false;
            main_note_activity();
        } else {
            if (!long_handled) {
                if (click_pending && now_ms - last_click_ms <= BOOT_DOUBLE_MS) {
                    click_pending = false;
                    menu_double_click();
                } else {
                    click_pending = true;
                    last_click_ms = now_ms;
                }
            }
        }
    }

    if (stable_level == IMAGE_MENU_BUTTON_ACTIVE_LEVEL && !long_handled &&
        now_ms - pressed_since_ms >= BOOT_LONG_MS) {
        long_handled = true;
        click_pending = false;
        main_note_activity();
        menu_long_press();
    }
    if (click_pending && now_ms - last_click_ms > BOOT_DOUBLE_MS) {
        click_pending = false;
        menu_single_click();
    }
}

static void handle_power_key(bool down, bool up, bool short_press,
                             bool *is_down, int64_t *down_since_us,
                             bool *shutdown_armed, int64_t *arm_deadline_us,
                             bool *shutdown_pending, bool *shutdown_done)
{
    const int64_t now = esp_timer_get_time();
    if (down) {
        *is_down = true;
        *down_since_us = now;
        main_note_activity();
    }
    if (short_press) {
        if (!*shutdown_armed) {
            *shutdown_armed = true;
            *arm_deadline_us = now + (int64_t)POWER_ARM_TIMEOUT_MS * 1000;
            ESP_LOGI(TAG, "power-off armed; hold PWRON for 5 seconds to confirm");
        } else if (!*shutdown_done) {
            *shutdown_armed = false;
            ESP_LOGI(TAG, "power-off cancelled");
        }
    }
    if (up) {
        *is_down = false;
        *down_since_us = 0;
    }
    if (*shutdown_armed && now >= *arm_deadline_us) {
        *shutdown_armed = false;
        ESP_LOGI(TAG, "power-off confirmation expired");
    }
    if (*shutdown_armed && *is_down && !*shutdown_pending && !*shutdown_done && *down_since_us > 0 &&
        now - *down_since_us >= (int64_t)POWER_CONFIRM_MS * 1000) {
        *shutdown_pending = true;
        *shutdown_armed = false;
        ESP_LOGW(TAG, "PWRON held for five seconds; shutdown confirmed");
    }
    if (*shutdown_pending && !*shutdown_done && !s_local_display_busy &&
        !web_server_screen_busy() && !image_store_busy()) {
        *shutdown_done = true;
        ESP_LOGW(TAG, "display idle; powering off");
        (void)axp2101_power_off();
    }
}

static void power_task(void *arg)
{
    (void)arg;
    const esp_err_t pmic_err = setup_pmic_irq();
    if (pmic_err != ESP_OK) ESP_LOGE(TAG, "PWRON init failed: %s", esp_err_to_name(pmic_err));

    bool power_down = false, shutdown_armed = false;
    bool shutdown_pending = false, shutdown_done = false;
    int64_t power_down_since = 0, shutdown_deadline = 0;
    while (1) {
        uint32_t events = 0;
        (void)xTaskNotifyWait(0, UINT32_MAX, &events, pdMS_TO_TICKS(20));
        if (pmic_err == ESP_OK && ((events & SCREEN_EVENT_PMIC_IRQ) || gpio_get_level(pmic_irq) == 0)) {
            bool down = false, up = false, short_press = false;
            esp_err_t err = axp2101_take_pwron_events(&down, &up, &short_press);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "PWRON IRQ read failed: %s", esp_err_to_name(err));
            } else {
                handle_power_key(down, up, short_press, &power_down, &power_down_since,
                                 &shutdown_armed, &shutdown_deadline,
                                 &shutdown_pending, &shutdown_done);
            }
            if (gpio_get_level(pmic_irq) == 0) {
                vTaskDelay(pdMS_TO_TICKS(5));
                xTaskNotify(xTaskGetCurrentTaskHandle(), SCREEN_EVENT_PMIC_IRQ, eSetBits);
            }
        }
        /* A long hold produces no repeated edge IRQ; evaluate elapsed time every 20 ms. */
        handle_power_key(false, false, false, &power_down, &power_down_since,
                         &shutdown_armed, &shutdown_deadline,
                         &shutdown_pending, &shutdown_done);

        const int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&s_activity_lock);
        const int64_t last = s_last_activity_us;
        portEXIT_CRITICAL(&s_activity_lock);
        if (!shutdown_done && !shutdown_pending && last > 0 &&
            now - last >= INACTIVITY_TIMEOUT_US) {
            shutdown_pending = true;
            ESP_LOGW(TAG, "five-minute inactivity timeout; shutdown pending");
        }
        if (shutdown_pending && !shutdown_done && !s_local_display_busy &&
            !web_server_screen_busy() && !image_store_busy()) {
            shutdown_done = true;
            ESP_LOGW(TAG, "display idle; powering off");
            (void)axp2101_power_off();
        }
    }
}

static void screen_task(void *arg)
{
    (void)arg;
    const esp_err_t boot_err = setup_boot_button();
    if (boot_err != ESP_OK) ESP_LOGE(TAG, "BOOT button init failed: %s", esp_err_to_name(boot_err));
    show_startup_content();

    while (1) {
        uint32_t events = 0;
        (void)xTaskNotifyWait(0, UINT32_MAX, &events, pdMS_TO_TICKS(20));
        if (boot_err == ESP_OK) handle_boot_button();
        if (events & SCREEN_EVENT_NETWORK) show_network_page();
    }
}

static void on_lan_ready(void)
{
    if (image_store_count() != 0 || s_menu_open) return;
    if (s_screen_task) xTaskNotify(s_screen_task, SCREEN_EVENT_NETWORK, eSetBits);
}

void app_main(void)
{
    main_note_activity();
    ESP_LOGI(TAG, "Eink E6 3.7 photo frame / ESP32-C5");
    esp_err_t err = board_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "board_init failed: %s", esp_err_to_name(err));
        return;
    }

    ESP_ERROR_CHECK(screen_driver_init());
    ESP_ERROR_CHECK(wifi_mgr_start()); /* Also initializes NVS before image_store_init. */
    ESP_ERROR_CHECK(image_store_init());
    ESP_ERROR_CHECK(web_server_start());

    if (xTaskCreate(power_task, "photo_frame_power", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "failed to create PMIC power-key task");
    }
    if (xTaskCreate(screen_task, "photo_frame_ui", 6144, NULL, 4, &s_screen_task) != pdPASS) {
        ESP_LOGE(TAG, "failed to create photo-frame UI task");
        show_startup_content();
    } else {
        wifi_mgr_set_ready_cb(on_lan_ready);
        if (wifi_mgr_is_sta_up()) xTaskNotify(s_screen_task, SCREEN_EVENT_NETWORK, eSetBits);
    }

    char url[48];
    wifi_mgr_service_url(url, sizeof(url));
    ESP_LOGI(TAG, "Photo-frame web UI: %s  images=%u/%u", url,
             (unsigned)image_store_count(), IMAGE_STORE_MAX_IMAGES);
}
