/*
 * Talks to both real services from an emulated ESP32 with made-up keys, and prints what they
 * said for check.py. No message can go out.
 *
 * SPDX-License-Identifier: MIT
 */
#include <inttypes.h>
#include <stdio.h>

#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "protocol_examples_common.h"
#include "whatsapp_alerts.h"

static void try_sender(const char *name, const whatsapp_alerts_config_t *config)
{
    whatsapp_alerts_handle_t whatsapp;
    ESP_ERROR_CHECK(whatsapp_alerts_new(config, &whatsapp));

    const char *const values[] = {"Freezer", "-4.5 °C"};
    whatsapp_alerts_result_t result;
    esp_err_t err = ESP_FAIL;
    /* A runner may lose a packet. */
    for (int i = 0; i < 3; ++i) {
        err = whatsapp_alerts_send_template(whatsapp, "+44 20 7946 0958", "sensor_alert", "en", values, 2, &result);
        if (err != ESP_ERR_HTTP_CONNECT && err != WHATSAPP_ALERTS_ERR_BUSY) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
    printf("\nRESULT|%s|%s|%d|%s\n", name, whatsapp_alerts_err_to_str(err), result.http, result.error);
    ESP_ERROR_CHECK(whatsapp_alerts_delete(whatsapp));
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(example_connect());
    const uint32_t before = esp_get_free_heap_size();

    const whatsapp_alerts_config_t meta = {.meta_phone_number_id = "100000000000000", .meta_access_token = "made-up"};
    try_sender("meta", &meta);
    const whatsapp_alerts_config_t arabybot = {.arabybot_send_key = "abk_made_up"};
    try_sender("arabybot", &arabybot);

    vTaskDelay(pdMS_TO_TICKS(2000));
    printf("\nMEMORY|stack %u of %u used|heap %" PRIu32 " at most, %" PRId32 " kept\n",
           (unsigned)(CONFIG_ESP_MAIN_TASK_STACK_SIZE - uxTaskGetStackHighWaterMark(NULL)), (unsigned)CONFIG_ESP_MAIN_TASK_STACK_SIZE,
           before - esp_get_minimum_free_heap_size(), (int32_t)(before - esp_get_free_heap_size()));
    printf("\nEND\n");
}
