#include "board.h"

#include "axp2101.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "pin_map.h"

static const char *TAG = "board";

static bool s_inited;
static bool s_spi_ready;
static bool s_i2c_ready;
static i2c_master_bus_handle_t s_i2c;
static SemaphoreHandle_t s_i2c_lock;
static SemaphoreHandle_t s_spi_lock;

static void config_pmic_irq_input(void)
{
    const gpio_config_t in = {
        .pin_bit_mask = 1ULL << pmic_irq,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&in));
}

static esp_err_t init_spi_bus(void)
{
    spi_bus_config_t buscfg = {
        .mosi_io_num = spi2_sdi,
        .miso_io_num = -1,
        .sclk_io_num = spi2_sck,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4096,
    };
    return spi_bus_initialize(BOARD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
}

static esp_err_t init_i2c_bus(void)
{
    i2c_master_bus_config_t cfg = {
        .i2c_port = BOARD_I2C_PORT,
        .sda_io_num = i2c0_sda,
        .scl_io_num = i2c0_scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&cfg, &s_i2c), TAG, "i2c bus");
    return ESP_OK;
}

esp_err_t board_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }

    if (s_i2c_lock == NULL) {
        s_i2c_lock = xSemaphoreCreateMutex();
        s_spi_lock = xSemaphoreCreateMutex();
        if (s_i2c_lock == NULL || s_spi_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
        config_pmic_irq_input();
    }

    if (!s_spi_ready) {
        ESP_RETURN_ON_ERROR(init_spi_bus(), TAG, "spi2");
        s_spi_ready = true;
    }
    if (!s_i2c_ready) {
        ESP_RETURN_ON_ERROR(init_i2c_bus(), TAG, "i2c0");
        s_i2c_ready = true;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_RETURN_ON_ERROR(axp2101_init(), TAG, "axp2101");
    vTaskDelay(pdMS_TO_TICKS(10));

    s_inited = true;
    ESP_LOGI(TAG, "ESP32-C5 photo-frame buses ready  SPI2 MOSI=%d CLK=%d CS_EPD=%d  I2C SDA=%d SCL=%d",
             (int)spi2_sdi, (int)spi2_sck, (int)eink_cs,
             (int)i2c0_sda, (int)i2c0_scl);
    return ESP_OK;
}

spi_host_device_t board_spi_host(void)
{
    return BOARD_SPI_HOST;
}

i2c_master_bus_handle_t board_i2c_bus(void)
{
    return s_i2c;
}

void board_i2c_lock(void)
{
    if (s_i2c_lock) {
        xSemaphoreTake(s_i2c_lock, portMAX_DELAY);
    }
}

void board_i2c_unlock(void)
{
    if (s_i2c_lock) {
        xSemaphoreGive(s_i2c_lock);
    }
}

void board_spi_lock(void)
{
    if (s_spi_lock) {
        xSemaphoreTake(s_spi_lock, portMAX_DELAY);
    }
}

void board_spi_unlock(void)
{
    if (s_spi_lock) {
        xSemaphoreGive(s_spi_lock);
    }
}

