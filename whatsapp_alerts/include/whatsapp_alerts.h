/*
 * Sends WhatsApp messages from an ESP32 through the official API.
 *
 *   const whatsapp_alerts_config_t config = {
 *       .meta_phone_number_id = CONFIG_META_PHONE_NUMBER_ID,
 *       .meta_access_token = CONFIG_META_ACCESS_TOKEN,
 *   };
 *   whatsapp_alerts_handle_t whatsapp;
 *   ESP_ERROR_CHECK(whatsapp_alerts_new(&config, &whatsapp));
 *
 *   const char *const values[] = {"Freezer", "-4.5 °C"};
 *   esp_err_t err = whatsapp_alerts_send_template(whatsapp, "+44 20 7946 0958", "sensor_alert", "en", values, 2, NULL);
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WHATSAPP_ALERTS_ERR_BASE 0x7e00
/** The same alert went out a moment ago, see `quiet_seconds`. */
#define WHATSAPP_ALERTS_ERR_TOO_SOON (WHATSAPP_ALERTS_ERR_BASE + 1)
/** Not a phone number with its country code. */
#define WHATSAPP_ALERTS_ERR_BAD_NUMBER (WHATSAPP_ALERTS_ERR_BASE + 2)
/** A text is empty or too long. */
#define WHATSAPP_ALERTS_ERR_BAD_TEXT (WHATSAPP_ALERTS_ERR_BASE + 3)
/** The API refused the message; `error` of the result says why. */
#define WHATSAPP_ALERTS_ERR_REFUSED (WHATSAPP_ALERTS_ERR_BASE + 4)
/** The message was not sent: too many messages, or a fault on their side. Try again after a minute. */
#define WHATSAPP_ALERTS_ERR_BUSY (WHATSAPP_ALERTS_ERR_BASE + 5)
/** The message was handed over and no answer came: it may have arrived, so do not send it again. */
#define WHATSAPP_ALERTS_ERR_UNCERTAIN (WHATSAPP_ALERTS_ERR_BASE + 6)

typedef struct whatsapp_alerts *whatsapp_alerts_handle_t;

/** Fill in either the two values of Meta or the send key of ArabyBot. The texts are copied. */
typedef struct {
    const char *meta_phone_number_id; /**< the id of the phone number, not the number itself */
    const char *meta_access_token;    /**< both come from the WhatsApp page of your app on developers.facebook.com */
    const char *arabybot_send_key;    /**< or a send key from Developer tools in ArabyBot's dashboard */
    int quiet_seconds;                /**< the same alert is not sent twice within this time; 0 is 60 seconds, -1 is no limit */
    int timeout_ms;                   /**< the longest wait for the network at each step; 0 is 15 seconds */
} whatsapp_alerts_config_t;

/** What the API said. */
typedef struct {
    int http;        /**< the HTTP status, 0 when there was none */
    char id[100];    /**< the message's id */
    char error[128]; /**< why a message was refused, in the words of the API */
} whatsapp_alerts_result_t;

/**
 * Makes a sender. It needs about 400 bytes and opens no connection yet.
 *
 * @return ESP_OK, ESP_ERR_NO_MEM, or ESP_ERR_INVALID_ARG when a key is missing or has a character
 *         that no key has
 */
esp_err_t whatsapp_alerts_new(const whatsapp_alerts_config_t *config, whatsapp_alerts_handle_t *out);

/** Frees the memory. No other task may still be using the sender. */
esp_err_t whatsapp_alerts_delete(whatsapp_alerts_handle_t handle);

/**
 * Sends an approved template: the way to write to somebody who has not written in the last 24
 * hours, which is what an alert needs.
 *
 * The same alert means the same number, the same template and the same first value, so let the
 * first value name the sensor. This waits for the answer, a second or two as a rule. TLS runs on
 * the stack of the task that calls: give it 8 KB. Several tasks may use one sender.
 *
 * @param to        the phone number with its country code; spaces, dashes and a + are fine
 * @param name      the name of the template
 * @param language  its language, such as "en" or "ar"
 * @param values    the texts for {{1}}, {{2}} and so on in its body; NULL when it has none
 * @param count     how many values there are
 * @param result    may be NULL
 *
 * @return ESP_OK when WhatsApp took the message, one of WHATSAPP_ALERTS_ERR_..., or the error of
 *         esp_http_client when there was no connection; then the message was not sent
 */
esp_err_t whatsapp_alerts_send_template(whatsapp_alerts_handle_t handle, const char *to, const char *name, const char *language,
                                        const char *const *values, size_t count, whatsapp_alerts_result_t *result);

/** Sends free text. WhatsApp delivers it only to somebody who wrote to the number in the last 24 hours. */
esp_err_t whatsapp_alerts_send_text(whatsapp_alerts_handle_t handle, const char *to, const char *text, whatsapp_alerts_result_t *result);

/** The outcome in a few English words, for the log. */
const char *whatsapp_alerts_err_to_str(esp_err_t err);

#ifdef __cplusplus
}
#endif
