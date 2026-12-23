/*
 * The part that needs no network and no ESP-IDF: phone numbers, the request's JSON and the
 * answer's JSON.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "whatsapp_alerts.h"

typedef struct {
    char to[16];
    const char *name; /* NULL for free text */
    const char *language;
    const char *const *values;
    size_t count;
    const char *text;
    char reference[17];
} wa_message_t;

/* "+20 100 123 4567", "0020-100-123-4567" and "201001234567" are the same number. */
bool wa_clean_number(const char *number, char out[16]);

/* Neither empty nor only white space, and not longer than this. */
bool wa_good_text(const char *text, size_t longest);

/* Only characters that belong in a header or an address, so that a wrong key cannot change the
 * request. */
bool wa_safe_key(const char *text);

/* The same number for the same alert. */
uint32_t wa_alert(const wa_message_t *message);
uint32_t wa_hash(uint32_t seed, const char *text);

/* Writes the request's body and returns its length without the zero at its end. Like snprintf, it
 * may be called with a size of 0 first to learn the length. */
size_t wa_body(char *out, size_t size, const wa_message_t *message, bool meta);

typedef struct {
    char text[128]; /* the last key or string; longer ones are cut */
    uint8_t length;
    char number[24]; /* the last number */
    uint8_t number_length;
    uint8_t depth;    /* how many { and [ are open */
    uint32_t objects; /* one bit for each open level: 1 is an object, 0 an array */
    bool key_next;
    bool in_string;
    bool escaped;
    uint8_t hex_left;
    uint16_t hex;
} wa_json_t;

/* Reads the answer one character at a time. Start from zeroes and set result. */
typedef struct {
    wa_json_t json;
    whatsapp_alerts_result_t *result;
    char top[10];
    uint8_t next; /* which value comes next */
    uint8_t rank; /* a sentence says more than a code */
} wa_answer_t;

/* False when the document is complete or is no JSON. */
bool wa_answer_feed(wa_answer_t *answer, char c);

/* What the HTTP status and the answer mean together. */
esp_err_t wa_outcome(const whatsapp_alerts_result_t *result);
