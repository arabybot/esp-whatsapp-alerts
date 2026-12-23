/*
 * Sends a WhatsApp message when a button is pressed or a door contact closes.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdbool.h>
#include <stddef.h>

#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "protocol_examples_common.h"
#include "sdkconfig.h"
#include "whatsapp_alerts.h"

static const char *TAG = "button_alert";

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(example_connect());

    const whatsapp_alerts_config_t config = {
#if CONFIG_EXAMPLE_SENDER_ARABYBOT
        .arabybot_send_key = CONFIG_EXAMPLE_ARABYBOT_SEND_KEY,
#else
        .meta_phone_number_id = CONFIG_EXAMPLE_META_PHONE_NUMBER_ID,
        .meta_access_token = CONFIG_EXAMPLE_META_ACCESS_TOKEN,
#endif
    };
    whatsapp_alerts_handle_t whatsapp;
    if (whatsapp_alerts_new(&config, &whatsapp) != ESP_OK) {
        ESP_LOGE(TAG, "fill in the keys under \"WhatsApp alert\" in idf.py menuconfig");
        return;
    }

    const gpio_config_t button = {
        .pin_bit_mask = 1ULL << CONFIG_EXAMPLE_BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&button));
    ESP_LOGI(TAG, "ready, press the button");

    bool was_pressed = false;
    while (true) {
        const bool pressed = gpio_get_level(CONFIG_EXAMPLE_BUTTON) == 0;
        if (pressed && !was_pressed) {
            /* The template says: Alert from {{1}}: it is now {{2}}. Please have a look. */
            const char *const values[] = {"Front door", "open"};
            whatsapp_alerts_result_t result;
            const esp_err_t err = whatsapp_alerts_send_template(whatsapp, CONFIG_EXAMPLE_TO, "sensor_alert", "en", values, 2, &result);
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "sent, id %s", result.id);
            } else {
                ESP_LOGE(TAG, "%s %s", whatsapp_alerts_err_to_str(err), result.error);
            }
        }
        was_pressed = pressed;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
