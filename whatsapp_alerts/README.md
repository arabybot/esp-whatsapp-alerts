# whatsapp_alerts

[![Component Registry](https://components.espressif.com/components/arabybot/whatsapp_alerts/badge.svg)](https://components.espressif.com/components/arabybot/whatsapp_alerts)
[![Tests](https://github.com/arabybot/esp-whatsapp-alerts/actions/workflows/tests.yml/badge.svg)](https://github.com/arabybot/esp-whatsapp-alerts/actions/workflows/tests.yml)

An ESP-IDF component that sends WhatsApp messages through the official API. Your phone tells you
when a door opens, a freezer gets warm or a tank runs empty.

```c
const whatsapp_alerts_config_t config = {
    .meta_phone_number_id = CONFIG_META_PHONE_NUMBER_ID,
    .meta_access_token = CONFIG_META_ACCESS_TOKEN,
};
whatsapp_alerts_handle_t whatsapp;
ESP_ERROR_CHECK(whatsapp_alerts_new(&config, &whatsapp));

const char *const values[] = {"Freezer", "-4.5 °C"};
whatsapp_alerts_result_t result;
esp_err_t err = whatsapp_alerts_send_template(whatsapp, "+44 20 7946 0958", "sensor_alert", "en", values, 2, &result);
if (err != ESP_OK) {
    ESP_LOGE(TAG, "%s %s", whatsapp_alerts_err_to_str(err), result.error);
}
```

There are two ways to send, and the rest of the code is the same for both:

| | You need | |
|---|---|---|
| `meta_phone_number_id` and `meta_access_token` | an app with WhatsApp on [developers.facebook.com](https://developers.facebook.com/docs/whatsapp/cloud-api/get-started) | straight to Meta's Cloud API, no other service in between |
| `arabybot_send_key` | an [ArabyBot](https://arabybot.com/?lang=en) account, which is a paid service | a send key that you can revoke at any time, and the answers of your customers in one inbox |

## What it takes care of

- **A sensor that flickers cannot send a hundred messages.** The same alert waits 60 seconds.
  Change it with `quiet_seconds`.
- **A message that may have arrived is not sent twice.** When the connection breaks after the
  message was handed over, the result is `WHATSAPP_ALERTS_ERR_UNCERTAIN`. With ArabyBot the
  component asks again by itself with the same reference, which is sent only once.
- **Your token stays private.** The certificate is always checked against the bundle of ESP-IDF.
- **The reason is readable.** `result.error` holds the sentence of the API itself, for example
  that a template does not exist in this language.
- **Several tasks may use one sender.**

## Install

```
idf.py add-dependency "arabybot/whatsapp_alerts^1.0.0"
```

ESP-IDF 5.3 or later. Or start from the example, which sends a message when the BOOT button is
pressed:

```
idf.py create-project-from-example "arabybot/whatsapp_alerts:button_alert"
```

The task that sends needs **8 KB of stack**, because TLS runs on it. For `app_main` set
`CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192`. On the emulated ESP32 a message
uses 4.5 KB of it, and 44 KB of heap until the answer is there.

## First message

1. Send the template `hello_world` in the language `en_US`, with `NULL` and `0` for the values:
   Meta puts that template in every new account.
2. Then make a template of your own. WhatsApp approves it once, usually within a day. The
   example uses one with the name `sensor_alert`, in English:

   ```
   Alert from {{1}}: it is now {{2}}. Please have a look.
   ```

**Why a template?** WhatsApp lets a business write free text only to somebody who wrote to it in
the last 24 hours. An alert comes when nobody has written, so it has to be a template. Use
`whatsapp_alerts_send_text` for an answer within those 24 hours.

## Results

Both functions wait for the answer, a second or two as a rule.

| Result | Meaning | Try again? |
|---|---|---|
| `ESP_OK` | WhatsApp took the message, `result.id` is its number | |
| `WHATSAPP_ALERTS_ERR_TOO_SOON` | the same alert was sent a moment ago | later |
| `WHATSAPP_ALERTS_ERR_BUSY` | not sent: too many messages, or a fault on their side | after a minute |
| `WHATSAPP_ALERTS_ERR_UNCERTAIN` | handed over, but no answer came: it may have arrived | no |
| `WHATSAPP_ALERTS_ERR_REFUSED` | the API refused it, see `result.error` | after a change |
| `WHATSAPP_ALERTS_ERR_BAD_NUMBER` | not a phone number with its country code | after a change |
| `WHATSAPP_ALERTS_ERR_BAD_TEXT` | a text is empty or too long | after a change |
| `ESP_ERR_HTTP_…` | not sent: no network, or a certificate that was not accepted | yes |

The same alert means the same number, the same template and the same first value. So let the
first value name the sensor.

`ESP_OK` means that WhatsApp accepted the message. Whether it was delivered and read comes later
to the webhook of your app, or to the dashboard of ArabyBot.

## Tests

For every change the component is compiled for the ESP32, S3, C3 and C6 with ESP-IDF 5.3, 5.5
and 6.1. An emulated ESP32 then talks to both real services with made-up keys, and each has to
answer that it does not know the key. The same code also runs on a computer, against a network
that breaks at every place. It has not been measured on every real chip: if something is wrong
on yours, please [open an issue](https://github.com/arabybot/esp-whatsapp-alerts/issues).

## More

- [WhatsApp alerts from Arduino and ESP32](https://arabybot.com/integrations/arduino?lang=en),
  with the steps for ArabyBot. For the Arduino IDE there is the library
  [WhatsAppAlerts](https://github.com/arabybot/WhatsAppAlerts).
- [The send API of ArabyBot](https://arabybot.com/developers?lang=en), for servers and apps.

Made by [ArabyBot](https://arabybot.com/?lang=en), a Meta Business Partner in Cairo. The code was
written with the help of Claude and is tested as described above. WhatsApp is a trademark of
Meta, who did not make this component.

MIT licence.
