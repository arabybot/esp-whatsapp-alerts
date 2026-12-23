/*
 * SPDX-License-Identifier: MIT
 */
#include "message.h"

#include <string.h>

#define DEEPEST 32

static bool blank(char c)
{
    return (uint8_t)c <= ' ';
}

static void copy(char *to, size_t size, const char *from)
{
    const size_t length = strlen(from);
    const size_t keep = length < size ? length : size - 1;
    memcpy(to, from, keep);
    to[keep] = 0;
}

bool wa_clean_number(const char *number, char out[16])
{
    if (number == NULL) {
        return false;
    }
    size_t length = 0;
    for (; *number != 0; ++number) {
        if (*number >= '0' && *number <= '9') {
            if (length == 2 && out[0] == '0' && out[1] == '0') {
                length = 0;
            }
            if (length == 15) {
                return false;
            }
            out[length++] = *number;
        } else if (strchr("+-() .", *number) == NULL) {
            return false;
        }
    }
    out[length] = 0;
    return length >= 8 && out[0] != '0';
}

bool wa_good_text(const char *text, size_t longest)
{
    if (text == NULL || strlen(text) > longest) {
        return false;
    }
    while (*text != 0) {
        if (!blank(*text++)) {
            return true;
        }
    }
    return false;
}

bool wa_safe_key(const char *text)
{
    if (text == NULL || *text == 0) {
        return false;
    }
    for (; *text != 0; ++text) {
        if (*text <= ' ' || *text > '~' || *text == '/' || *text == '?' || *text == '#') {
            return false;
        }
    }
    return true;
}

/* FNV-1a */
uint32_t wa_hash(uint32_t seed, const char *text)
{
    while (*text != 0) {
        seed = (seed ^ (uint8_t)*text++) * 16777619u;
    }
    return (seed ^ 0xFFu) * 16777619u; /* "ab" + "c" is not "a" + "bc" */
}

uint32_t wa_alert(const wa_message_t *message)
{
    const uint32_t to = wa_hash(2166136261u, message->to);
    if (message->name == NULL) {
        return wa_hash(wa_hash(to, ""), message->text);
    }
    return wa_hash(wa_hash(to, message->name), message->count > 0 ? message->values[0] : "");
}

/* ---- The request ---- */

typedef struct {
    char *text;
    size_t size;
    size_t length;
} out_t;

static void put(out_t *out, char c)
{
    if (out->length < out->size) {
        out->text[out->length] = c;
    }
    ++out->length;
}

static void raw(out_t *out, const char *text)
{
    while (*text != 0) {
        put(out, *text++);
    }
}

/* A JSON string. On one line, white space of any kind and length becomes one space, because
 * WhatsApp refuses a template whose value has line breaks, tabs or many spaces. */
static void string(out_t *out, const char *text, bool one_line)
{
    static const char hex[] = "0123456789abcdef";
    put(out, '"');
    while (one_line && blank(*text) && *text != 0) {
        ++text;
    }
    for (; *text != 0; ++text) {
        const char c = *text;
        if (one_line && blank(c)) {
            while (blank(text[1]) && text[1] != 0) {
                ++text;
            }
            if (text[1] != 0) {
                put(out, ' ');
            }
        } else if (c == '"' || c == '\\') {
            put(out, '\\');
            put(out, c);
        } else if (c == '\n') {
            raw(out, "\\n");
        } else if ((uint8_t)c < ' ') {
            raw(out, "\\u00");
            put(out, hex[c >> 4 & 15]);
            put(out, hex[c & 15]);
        } else {
            put(out, c);
        }
    }
    put(out, '"');
}

static void meta_body(out_t *out, const wa_message_t *message)
{
    raw(out, "{\"messaging_product\":\"whatsapp\",\"recipient_type\":\"individual\",\"to\":\"");
    raw(out, message->to);
    if (message->name == NULL) {
        raw(out, "\",\"type\":\"text\",\"text\":{\"preview_url\":false,\"body\":");
        string(out, message->text, false);
        raw(out, "}}");
        return;
    }
    raw(out, "\",\"type\":\"template\",\"template\":{\"name\":");
    string(out, message->name, true);
    raw(out, ",\"language\":{\"code\":");
    string(out, message->language, true);
    put(out, '}');
    if (message->count > 0) {
        raw(out, ",\"components\":[{\"type\":\"body\",\"parameters\":[");
        for (size_t i = 0; i < message->count; ++i) {
            raw(out, i > 0 ? ",{\"type\":\"text\",\"text\":" : "{\"type\":\"text\",\"text\":");
            string(out, message->values[i], true);
            put(out, '}');
        }
        raw(out, "]}]");
    }
    raw(out, "}}");
}

static void arabybot_body(out_t *out, const wa_message_t *message)
{
    raw(out, "{\"to\":\"");
    raw(out, message->to);
    raw(out, "\",\"reference\":\"");
    raw(out, message->reference);
    if (message->name == NULL) {
        raw(out, "\",\"text\":");
        string(out, message->text, false);
        put(out, '}');
        return;
    }
    raw(out, "\",\"template\":");
    string(out, message->name, true);
    raw(out, ",\"language\":");
    string(out, message->language, true);
    raw(out, ",\"variables\":[");
    for (size_t i = 0; i < message->count; ++i) {
        if (i > 0) {
            put(out, ',');
        }
        string(out, message->values[i], true);
    }
    raw(out, "]}");
}

size_t wa_body(char *out, size_t size, const wa_message_t *message, bool meta)
{
    out_t body = {.text = out, .size = size > 0 ? size - 1 : 0, .length = 0};
    if (meta) {
        meta_body(&body, message);
    } else {
        arabybot_body(&body, message);
    }
    if (size > 0) {
        out[body.length < size ? body.length : size - 1] = 0;
    }
    return body.length;
}

/* ---- The answer ---- */

typedef enum { JSON_NOTHING, JSON_KEY, JSON_STRING, JSON_OPEN, JSON_CLOSE, JSON_COMMA, JSON_BAD } json_event_t;

static void keep(wa_json_t *json, int c)
{
    if (json->length + 1u < sizeof(json->text)) {
        json->text[json->length++] = (char)c;
        json->text[json->length] = 0;
    }
}

/* Error messages come in many languages, so the escaped letters are kept as UTF-8. */
static void keep_letter(wa_json_t *json, uint16_t letter)
{
    if (letter < 0x80) {
        keep(json, letter);
    } else if (letter < 0x800) {
        keep(json, 0xC0 | (letter >> 6));
        keep(json, 0x80 | (letter & 0x3F));
    } else if (letter >= 0xD800 && letter < 0xE000) {
        keep(json, '?'); /* half of a picture character */
    } else {
        keep(json, 0xE0 | (letter >> 12));
        keep(json, 0x80 | ((letter >> 6) & 0x3F));
        keep(json, 0x80 | (letter & 0x3F));
    }
}

static bool in_object(const wa_json_t *json)
{
    return json->depth > 0 && ((json->objects >> (json->depth - 1)) & 1u) != 0;
}

static json_event_t feed_string(wa_json_t *json, char c)
{
    if (json->hex_left > 0) {
        int digit;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            digit = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            digit = c - 'A' + 10;
        } else {
            return JSON_BAD;
        }
        json->hex = (uint16_t)(json->hex << 4 | digit);
        if (--json->hex_left == 0) {
            keep_letter(json, json->hex);
        }
        return JSON_NOTHING;
    }
    if (json->escaped) {
        json->escaped = false;
        if (c == 'u') {
            json->hex_left = 4;
            json->hex = 0;
        } else {
            keep(json, strchr("nrtbf", c) != NULL && c != 0 ? ' ' : c);
        }
        return JSON_NOTHING;
    }
    if (c == '\\') {
        json->escaped = true;
        return JSON_NOTHING;
    }
    if (c != '"') {
        keep(json, c);
        return JSON_NOTHING;
    }
    json->in_string = false;
    if (json->key_next) {
        json->key_next = false;
        json->number[0] = 0;
        json->number_length = 0;
        return JSON_KEY;
    }
    return JSON_STRING;
}

static json_event_t json_feed(wa_json_t *json, char c)
{
    if (json->in_string) {
        return feed_string(json, c);
    }
    switch (c) {
    case '"':
        json->in_string = true;
        json->length = 0;
        json->text[0] = 0;
        return JSON_NOTHING;
    case '{':
    case '[':
        if (json->depth == DEEPEST) {
            return JSON_BAD;
        }
        if (c == '{') {
            json->objects |= (uint32_t)1 << json->depth;
        } else {
            json->objects &= ~((uint32_t)1 << json->depth);
        }
        ++json->depth;
        json->key_next = c == '{';
        return JSON_OPEN;
    case '}':
    case ']':
        if (json->depth == 0 || in_object(json) != (c == '}')) {
            return JSON_BAD;
        }
        --json->depth;
        json->key_next = false;
        return JSON_CLOSE;
    case ',':
        if (json->depth == 0) {
            return JSON_BAD;
        }
        json->key_next = in_object(json);
        return JSON_COMMA;
    default:
        /* An answer that is a web page is seen at once, because nothing may stand before the
         * first bracket. */
        if (json->depth == 0) {
            return blank(c) ? JSON_NOTHING : JSON_BAD;
        }
        if (((c >= '0' && c <= '9') || c == '-') && json->number_length + 1u < sizeof(json->number)) {
            json->number[json->number_length++] = c;
            json->number[json->number_length] = 0;
        }
        return JSON_NOTHING;
    }
}

enum { ELSEWHERE, CODE, SENTENCE, ID };

/*
 * Meta:     {"messages":[{"id":"wamid..."}]}  or {"error":{"message":"...","code":190}}
 * ArabyBot: {"id":123,"status":"accepted"}    or {"error_code":"INVALID_KEY","message_en":"..."}
 */
static uint8_t place_of(const wa_answer_t *answer)
{
    const wa_json_t *json = &answer->json;
    const uint8_t depth = json->depth;
    if (strcmp(json->text, "id") == 0 && (depth == 1 || (depth == 3 && strcmp(answer->top, "messages") == 0))) {
        return ID;
    }
    if (depth == 1 && strcmp(json->text, "error_code") == 0) {
        return CODE;
    }
    if ((depth == 1 && strcmp(json->text, "message_en") == 0)
        || (depth == 2 && strcmp(answer->top, "error") == 0 && strcmp(json->text, "message") == 0)) {
        return SENTENCE;
    }
    return ELSEWHERE;
}

bool wa_answer_feed(wa_answer_t *answer, char c)
{
    wa_json_t *json = &answer->json;
    whatsapp_alerts_result_t *result = answer->result;
    const json_event_t event = json_feed(json, c);
    switch (event) {
    case JSON_BAD:
        return false;
    case JSON_KEY:
        if (json->depth == 1) {
            copy(answer->top, sizeof(answer->top), json->text);
        }
        answer->next = place_of(answer);
        break;
    case JSON_STRING:
        if (answer->next == ID) {
            copy(result->id, sizeof(result->id), json->text);
        } else if (answer->next > answer->rank) {
            answer->rank = answer->next;
            copy(result->error, sizeof(result->error), json->text);
        }
        answer->next = ELSEWHERE;
        break;
    case JSON_COMMA:
    case JSON_CLOSE:
        if (answer->next == ID) {
            copy(result->id, sizeof(result->id), json->number);
            answer->next = ELSEWHERE;
        }
        break;
    case JSON_OPEN:
    case JSON_NOTHING:
        break;
    }
    return event != JSON_CLOSE || json->depth > 0;
}

esp_err_t wa_outcome(const whatsapp_alerts_result_t *result)
{
    if (result->http == 200 && result->id[0] != 0) {
        return ESP_OK;
    }
    if (result->http < 300) {
        return WHATSAPP_ALERTS_ERR_UNCERTAIN;
    }
    return result->http == 429 || result->http >= 500 ? WHATSAPP_ALERTS_ERR_BUSY : WHATSAPP_ALERTS_ERR_REFUSED;
}
