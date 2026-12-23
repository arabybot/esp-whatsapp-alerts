/*
 * SPDX-License-Identifier: MIT
 */
#include "whatsapp_alerts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "message.h"

#define META_MESSAGES "https://graph.facebook.com/v27.0/%s/messages"
#define ARABYBOT_TEMPLATE "https://app.arabybot.com/api/v1/messages/template"
#define ARABYBOT_TEXT "https://app.arabybot.com/api/v1/messages/text"
#define TIMEOUT_MS 15000
#define QUIET_SECONDS 60
#define PAUSE_MS 1500
#define LONGEST_VALUE 1024
#define LONGEST_TEXT 4096
#define LARGEST_ANSWER (32 * 1024)

typedef struct {
    uint32_t alert;
    int64_t at; /* 0 when the place is empty */
} recent_t;

struct whatsapp_alerts {
    SemaphoreHandle_t lock;
    char *authorization; /* "Bearer " and the token or the send key */
    char *meta_url;      /* NULL for ArabyBot */
    int timeout_ms;
    int quiet_seconds;
    recent_t recent[8];
};

/* ---- One request ---- */

/* The error of the HTTP client means that the message was not sent. */
static esp_err_t exchange(esp_http_client_handle_t client, const char *body, size_t length, whatsapp_alerts_result_t *result)
{
    esp_err_t err = esp_http_client_open(client, (int)length);
    if (err != ESP_OK) {
        return err;
    }
    for (size_t sent = 0; sent < length;) {
        const int wrote = esp_http_client_write(client, body + sent, (int)(length - sent));
        if (wrote <= 0) {
            return ESP_ERR_HTTP_WRITE_DATA; /* half a request is no message */
        }
        sent += (size_t)wrote;
    }
    if (esp_http_client_fetch_headers(client) < 0) {
        return WHATSAPP_ALERTS_ERR_UNCERTAIN;
    }
    result->http = esp_http_client_get_status_code(client);

    wa_answer_t answer = {.result = result};
    char piece[128];
    bool more = true;
    for (int all = 0; more && all < LARGEST_ANSWER;) {
        const int got = esp_http_client_read(client, piece, sizeof(piece));
        if (got <= 0) {
            break;
        }
        all += got;
        for (int i = 0; more && i < got; ++i) {
            more = wa_answer_feed(&answer, piece[i]);
        }
    }
    return wa_outcome(result);
}

static esp_err_t deliver(whatsapp_alerts_handle_t handle, const wa_message_t *message, const char *body, size_t length,
                         whatsapp_alerts_result_t *result)
{
    memset(result, 0, sizeof(*result));
    const esp_http_client_config_t config = {
        .url = handle->meta_url != NULL ? handle->meta_url : message->name != NULL ? ARABYBOT_TEMPLATE : ARABYBOT_TEXT,
        .method = HTTP_METHOD_POST,
        .user_agent = "whatsapp_alerts/1.0 (ESP-IDF)",
        .timeout_ms = handle->timeout_ms,
        .buffer_size_tx = (int)(strlen(handle->authorization) + 512), /* one header has to fit whole */
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = esp_http_client_set_header(client, "Authorization", handle->authorization);
    if (err == ESP_OK) {
        err = esp_http_client_set_header(client, "Content-Type", "application/json");
    }
    if (err == ESP_OK) {
        err = esp_http_client_set_header(client, "Accept", "application/json");
    }
    if (err == ESP_OK) {
        err = exchange(client, body, length, result);
    }
    esp_http_client_cleanup(client);
    return err;
}

/* ---- The quiet time ---- */

static bool too_soon(const struct whatsapp_alerts *handle, uint32_t alert)
{
    const int64_t now = esp_timer_get_time();
    for (size_t i = 0; i < sizeof(handle->recent) / sizeof(handle->recent[0]); ++i) {
        const recent_t *one = &handle->recent[i];
        if (one->at != 0 && one->alert == alert && now - one->at < (int64_t)handle->quiet_seconds * 1000000) {
            return true;
        }
    }
    return false;
}

/* In the place of the same alert, or else of the oldest one. An empty place is the oldest. */
static void remember(struct whatsapp_alerts *handle, uint32_t alert)
{
    recent_t *place = &handle->recent[0];
    for (size_t i = 0; i < sizeof(handle->recent) / sizeof(handle->recent[0]); ++i) {
        recent_t *one = &handle->recent[i];
        if (one->at != 0 && one->alert == alert) {
            place = one;
            break;
        }
        if (one->at < place->at) {
            place = one;
        }
    }
    place->alert = alert;
    place->at = esp_timer_get_time();
}

/* ---- Sending ---- */

static esp_err_t send_locked(whatsapp_alerts_handle_t handle, wa_message_t *message, whatsapp_alerts_result_t *result)
{
    const uint32_t alert = wa_alert(message);
    if (too_soon(handle, alert)) {
        return WHATSAPP_ALERTS_ERR_TOO_SOON;
    }

    /* ArabyBot sends one reference once, however often it is asked. So when no answer comes, the
     * same message can be handed over again. Meta has nothing like it. */
    snprintf(message->reference, sizeof(message->reference), "%08x%08x", (unsigned)esp_random(),
             (unsigned)(esp_random() ^ alert ^ (uint32_t)esp_timer_get_time()));

    const bool meta = handle->meta_url != NULL;
    const size_t length = wa_body(NULL, 0, message, meta);
    char *body = malloc(length + 1);
    if (body == NULL) {
        return ESP_ERR_NO_MEM;
    }
    wa_body(body, length + 1, message, meta);

    esp_err_t err = deliver(handle, message, body, length, result);
    const bool again = err == WHATSAPP_ALERTS_ERR_UNCERTAIN || err == WHATSAPP_ALERTS_ERR_BUSY;
    if (!meta && again && result->http != 202 && result->http != 429) {
        vTaskDelay(pdMS_TO_TICKS(PAUSE_MS));
        whatsapp_alerts_result_t second;
        const esp_err_t second_err = deliver(handle, message, body, length, &second);
        /* When the second try finds no network, the first answer still stands. */
        if (second_err == ESP_OK || second_err >= WHATSAPP_ALERTS_ERR_BASE) {
            err = second_err;
            *result = second;
        }
    }
    free(body);
    if (err == ESP_OK || err == WHATSAPP_ALERTS_ERR_UNCERTAIN) {
        remember(handle, alert);
    }
    return err;
}

static esp_err_t send_message(whatsapp_alerts_handle_t handle, wa_message_t *message, whatsapp_alerts_result_t *result)
{
    whatsapp_alerts_result_t own;
    if (result == NULL) {
        result = &own;
    }
    memset(result, 0, sizeof(*result));
    xSemaphoreTake(handle->lock, portMAX_DELAY);
    const esp_err_t err = send_locked(handle, message, result);
    xSemaphoreGive(handle->lock);
    return err;
}

esp_err_t whatsapp_alerts_send_template(whatsapp_alerts_handle_t handle, const char *to, const char *name, const char *language,
                                        const char *const *values, size_t count, whatsapp_alerts_result_t *result)
{
    if (handle == NULL || (values == NULL && count > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    wa_message_t message = {.name = name, .language = language, .values = values, .count = count};
    if (!wa_clean_number(to, message.to)) {
        return WHATSAPP_ALERTS_ERR_BAD_NUMBER;
    }
    bool good = wa_good_text(name, LONGEST_VALUE) && wa_good_text(language, LONGEST_VALUE);
    for (size_t i = 0; good && i < count; ++i) {
        good = wa_good_text(values[i], LONGEST_VALUE);
    }
    return good ? send_message(handle, &message, result) : WHATSAPP_ALERTS_ERR_BAD_TEXT;
}

esp_err_t whatsapp_alerts_send_text(whatsapp_alerts_handle_t handle, const char *to, const char *text, whatsapp_alerts_result_t *result)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    wa_message_t message = {.text = text};
    if (!wa_clean_number(to, message.to)) {
        return WHATSAPP_ALERTS_ERR_BAD_NUMBER;
    }
    return wa_good_text(text, LONGEST_TEXT) ? send_message(handle, &message, result) : WHATSAPP_ALERTS_ERR_BAD_TEXT;
}

/* ---- The sender ---- */

/* A new text of the format with its one %s filled in. */
static char *filled(const char *format, const char *value)
{
    const size_t size = strlen(format) + strlen(value) + 1;
    char *out = malloc(size);
    if (out != NULL) {
        snprintf(out, size, format, value);
    }
    return out;
}

esp_err_t whatsapp_alerts_new(const whatsapp_alerts_config_t *config, whatsapp_alerts_handle_t *out)
{
    if (config == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const bool meta = config->meta_access_token != NULL || config->meta_phone_number_id != NULL;
    const char *key = meta ? config->meta_access_token : config->arabybot_send_key;
    if (!wa_safe_key(key) || (meta && (config->arabybot_send_key != NULL || !wa_safe_key(config->meta_phone_number_id)))) {
        return ESP_ERR_INVALID_ARG;
    }

    whatsapp_alerts_handle_t handle = calloc(1, sizeof(*handle));
    if (handle == NULL) {
        return ESP_ERR_NO_MEM;
    }
    handle->timeout_ms = config->timeout_ms > 0 ? config->timeout_ms : TIMEOUT_MS;
    handle->quiet_seconds = config->quiet_seconds == 0 ? QUIET_SECONDS : config->quiet_seconds;
    handle->lock = xSemaphoreCreateMutex();
    handle->authorization = filled("Bearer %s", key);
    handle->meta_url = meta ? filled(META_MESSAGES, config->meta_phone_number_id) : NULL;
    if (handle->lock == NULL || handle->authorization == NULL || (meta && handle->meta_url == NULL)) {
        whatsapp_alerts_delete(handle);
        return ESP_ERR_NO_MEM;
    }
    *out = handle;
    return ESP_OK;
}

esp_err_t whatsapp_alerts_delete(whatsapp_alerts_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (handle->lock != NULL) {
        vSemaphoreDelete(handle->lock);
    }
    free(handle->authorization);
    free(handle->meta_url);
    free(handle);
    return ESP_OK;
}

const char *whatsapp_alerts_err_to_str(esp_err_t err)
{
    switch (err) {
    case ESP_OK:
        return "sent";
    case WHATSAPP_ALERTS_ERR_TOO_SOON:
        return "the same alert was sent a moment ago";
    case WHATSAPP_ALERTS_ERR_BAD_NUMBER:
        return "this is not a phone number with its country code";
    case WHATSAPP_ALERTS_ERR_BAD_TEXT:
        return "a text is empty or too long";
    case WHATSAPP_ALERTS_ERR_REFUSED:
        return "the API refused the message";
    case WHATSAPP_ALERTS_ERR_BUSY:
        return "not sent: the service is busy, try again after a minute";
    case WHATSAPP_ALERTS_ERR_UNCERTAIN:
        return "no answer came, the message may have arrived";
    default:
        return esp_err_to_name(err);
    }
}
