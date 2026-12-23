// Runs the component on a computer against a network that breaks at every place.
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <whatsapp_alerts.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(condition)                                                      \
  do {                                                                        \
    if (!(condition)) {                                                       \
      ++failures;                                                             \
      std::cout << __FILE__ << ":" << __LINE__ << ": " << #condition << "\n"; \
    }                                                                         \
  } while (0)
#define SAME(a, b)                                                                                                        \
  do {                                                                                                                    \
    const std::string left = (a), right = (b);                                                                            \
    if (left != right) {                                                                                                  \
      ++failures;                                                                                                         \
      std::cout << __FILE__ << ":" << __LINE__ << ":\n  " << left << "\n  " << right << "\n";                             \
    }                                                                                                                     \
  } while (0)

struct Answer {
  int status = 0;  // 0: no answer comes
  std::string body;
};
struct Asked {
  std::string url, body;
  std::map<std::string, std::string> headers;
};

static std::deque<Answer> answers;  // the last one stays
static std::vector<Asked> asked;
static size_t piece = 100000;
static int refusals = 0;      // this many connections fail
static size_t breakAt = 0;    // the connection breaks after this many bytes of the body
static int64_t now = 1000000;
static int clients = 0, locks = 0, locked = 0;

struct fake_client {
  Asked request;
  Answer answer;
  size_t length = 0, at = 0, tx = 0;
};
struct fake_lock {
  bool taken = false;
};

extern "C" {
const char* esp_err_to_name(esp_err_t) { return "ESP_ERR_SOMETHING"; }
esp_err_t esp_crt_bundle_attach(void*) { return ESP_OK; }
uint32_t esp_random(void) {
  static uint32_t last = 7;
  return last = last * 1103515245u + 12345u;
}
int64_t esp_timer_get_time(void) { return now; }
static bool lostInThePause = false;
void vTaskDelay(TickType_t ticks) {
  now += static_cast<int64_t>(ticks) * 1000;
  if (lostInThePause) refusals = 1;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void) {
  ++locks;
  return new fake_lock;
}
int xSemaphoreTake(SemaphoreHandle_t lock, TickType_t) {
  CHECK(!lock->taken);
  lock->taken = true;
  ++locked;
  return 1;
}
int xSemaphoreGive(SemaphoreHandle_t lock) {
  CHECK(lock->taken);
  lock->taken = false;
  --locked;
  return 1;
}
void vSemaphoreDelete(SemaphoreHandle_t lock) {
  --locks;
  delete lock;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config) {
  CHECK(config->crt_bundle_attach == esp_crt_bundle_attach);
  CHECK(config->method == HTTP_METHOD_POST);
  ++clients;
  fake_client* client = new fake_client;
  client->request.url = config->url;
  client->tx = static_cast<size_t>(config->buffer_size_tx);
  return client;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char* key, const char* value) {
  CHECK(strlen(key) + strlen(value) + 4 < client->tx);
  client->request.headers[key] = value;
  return ESP_OK;
}
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int write_len) {
  CHECK(locked == 1);
  client->length = static_cast<size_t>(write_len);
  if (refusals > 0) {
    --refusals;
    return ESP_ERR_HTTP_CONNECT;
  }
  return ESP_OK;
}
int esp_http_client_write(esp_http_client_handle_t client, const char* buffer, int len) {
  const size_t size = std::min(piece, static_cast<size_t>(len));
  if (breakAt > 0 && client->request.body.size() + size > breakAt) return -1;
  client->request.body.append(buffer, size);
  return static_cast<int>(size);
}
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client) {
  CHECK(client->request.body.size() == client->length);
  asked.push_back(client->request);
  client->answer = answers.front();
  if (answers.size() > 1) answers.pop_front();
  return client->answer.status == 0 ? ESP_FAIL : 0;
}
int esp_http_client_get_status_code(esp_http_client_handle_t client) { return client->answer.status; }
int esp_http_client_read(esp_http_client_handle_t client, char* buffer, int len) {
  const size_t size = std::min({piece, static_cast<size_t>(len), client->answer.body.size() - client->at});
  memcpy(buffer, client->answer.body.data() + client->at, size);
  client->at += size;
  return static_cast<int>(size);
}
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client) {
  --clients;
  delete client;
  return ESP_OK;
}
}

static const Answer kMetaOk = {200,
    "{\"messaging_product\":\"whatsapp\",\"contacts\":[{\"input\":\"442079460958\",\"wa_id\":\"442079460958\"}],"
    "\"messages\":[{\"id\":\"wamid.HBgMNDQyMDc5NDYwOTU4FQIAERgSN0E1QjZDN0Q4RTlGMEExQjJDAA==\",\"message_status\":\"accepted\"}]}"};
static const Answer kOurOk = {200, "{\"success\":true,\"id\":48213,\"message_id\":\"wamid.X\",\"status\":\"accepted\",\"to\":\"442079460958\"}"};

// A sender with a fresh network behind it.
class Sender {
 public:
  Sender(const whatsapp_alerts_config_t& config, std::deque<Answer> list) {
    answers = list;
    asked.clear();
    piece = 100000;
    refusals = 0;
    breakAt = 0;
    CHECK(whatsapp_alerts_new(&config, &handle_) == ESP_OK);
  }
  ~Sender() {
    CHECK(whatsapp_alerts_delete(handle_) == ESP_OK);
    CHECK(clients == 0 && locks == 0 && locked == 0);
  }
  esp_err_t alert(const char* to, const char* name, const char* language, std::vector<const char*> values = {}) {
    return whatsapp_alerts_send_template(handle_, to, name, language, values.data(), values.size(), &result);
  }
  esp_err_t text(const char* to, const char* text) { return whatsapp_alerts_send_text(handle_, to, text, &result); }

  whatsapp_alerts_result_t result = {};

 private:
  whatsapp_alerts_handle_t handle_ = nullptr;
};

static whatsapp_alerts_config_t meta(const char* id = "106540352242922", const char* token = "EAAtoken") {
  whatsapp_alerts_config_t config = {};
  config.meta_phone_number_id = id;
  config.meta_access_token = token;
  return config;
}
static whatsapp_alerts_config_t arabybot(const char* key = "abk_key") {
  whatsapp_alerts_config_t config = {};
  config.arabybot_send_key = key;
  return config;
}

static std::string withoutReference(std::string body, std::string* reference = nullptr) {
  const size_t at = body.find("\"reference\":\"");
  CHECK(at != std::string::npos);
  if (reference) *reference = body.substr(at + 13, 16);
  CHECK(body[at + 29] == '"');
  body.replace(at + 13, 16, "REF");
  return body;
}

static const char* const kTo = "442079460958";

int main() {
  for (size_t size : std::vector<size_t>{1, 3, 64, 100000}) {  // a template through Meta, in pieces of every size
    Sender whatsapp(meta(), {kMetaOk});
    piece = size;
    CHECK(whatsapp.alert("+44 20 7946 0958", "sensor_alert", "en", {"Freezer", " -4.5 \xC2\xB0" "C\n\tand \"rising\"  "}) == ESP_OK);
    CHECK(whatsapp.result.http == 200);
    SAME(whatsapp.result.id, "wamid.HBgMNDQyMDc5NDYwOTU4FQIAERgSN0E1QjZDN0Q4RTlGMEExQjJDAA==");
    CHECK(asked.size() == 1);
    SAME(asked[0].url, "https://graph.facebook.com/v27.0/106540352242922/messages");
    SAME(asked[0].headers["Authorization"], "Bearer EAAtoken");
    SAME(asked[0].headers["Content-Type"], "application/json");
    SAME(asked[0].body,
         "{\"messaging_product\":\"whatsapp\",\"recipient_type\":\"individual\",\"to\":\"442079460958\",\"type\":\"template\","
         "\"template\":{\"name\":\"sensor_alert\",\"language\":{\"code\":\"en\"},\"components\":[{\"type\":\"body\",\"parameters\":["
         "{\"type\":\"text\",\"text\":\"Freezer\"},{\"type\":\"text\",\"text\":\"-4.5 \xC2\xB0" "C and \\\"rising\\\"\"}]}]}}");
  }

  {  // the other three kinds of message
    Sender whatsapp(meta(), {kMetaOk});
    CHECK(whatsapp.alert(kTo, "hello", "ar") == ESP_OK);
    CHECK(asked[0].body.find("components") == std::string::npos);
    CHECK(whatsapp.text(kTo, "Two\nlines \\ \x01") == ESP_OK);
    SAME(asked[1].body,
         "{\"messaging_product\":\"whatsapp\",\"recipient_type\":\"individual\",\"to\":\"442079460958\",\"type\":\"text\","
         "\"text\":{\"preview_url\":false,\"body\":\"Two\\nlines \\\\ \\u0001\"}}");
  }
  {
    Sender whatsapp(arabybot(), {kOurOk});
    CHECK(whatsapp.alert("0044 (20) 7946-0958", "sensor_alert", "en", {"Door", "open"}) == ESP_OK);
    SAME(whatsapp.result.id, "48213");
    SAME(asked[0].url, "https://app.arabybot.com/api/v1/messages/template");
    SAME(asked[0].headers["Authorization"], "Bearer abk_key");
    SAME(withoutReference(asked[0].body),
         "{\"to\":\"442079460958\",\"reference\":\"REF\",\"template\":\"sensor_alert\",\"language\":\"en\",\"variables\":[\"Door\",\"open\"]}");
    CHECK(whatsapp.text(kTo, "Hello") == ESP_OK);
    SAME(asked[1].url, "https://app.arabybot.com/api/v1/messages/text");
    SAME(withoutReference(asked[1].body), "{\"to\":\"442079460958\",\"reference\":\"REF\",\"text\":\"Hello\"}");
  }

  {  // numbers and texts
    Sender whatsapp(meta(), {kMetaOk});
    for (const char* bad : {"", "01001234567", "+20", "20100123456789012", "20 100 abc 4567", "+", "00", "2010012\r\n34567"}) {
      CHECK(whatsapp.text(bad, "x") == WHATSAPP_ALERTS_ERR_BAD_NUMBER);
    }
    CHECK(whatsapp.text(nullptr, "x") == WHATSAPP_ALERTS_ERR_BAD_NUMBER);
    for (const char* bad : {"", " \n "}) CHECK(whatsapp.text(kTo, bad) == WHATSAPP_ALERTS_ERR_BAD_TEXT);
    CHECK(whatsapp.text(kTo, nullptr) == WHATSAPP_ALERTS_ERR_BAD_TEXT);
    CHECK(whatsapp.text(kTo, std::string(4097, 'a').c_str()) == WHATSAPP_ALERTS_ERR_BAD_TEXT);
    CHECK(whatsapp.alert(kTo, "a", "en", {"x", ""}) == WHATSAPP_ALERTS_ERR_BAD_TEXT);
    CHECK(whatsapp.alert(kTo, "a", "en", {nullptr}) == WHATSAPP_ALERTS_ERR_BAD_TEXT);
    CHECK(whatsapp.alert(kTo, "", "en", {"x"}) == WHATSAPP_ALERTS_ERR_BAD_TEXT);
    CHECK(whatsapp.alert(kTo, "a", nullptr, {"x"}) == WHATSAPP_ALERTS_ERR_BAD_TEXT);
    CHECK(asked.empty());
    CHECK(whatsapp.text(kTo, std::string(4096, '"').c_str()) == ESP_OK);
    CHECK(asked[0].body.size() > 8192);
  }

  {  // a sender without a key, or with one that would change the request
    whatsapp_alerts_handle_t handle = nullptr;
    whatsapp_alerts_config_t both = meta();
    both.arabybot_send_key = "abk_key";
    for (const whatsapp_alerts_config_t& bad : {whatsapp_alerts_config_t{}, meta(""), meta("1", ""), meta(nullptr), meta("1", nullptr), meta("1", "t\r\nX: y"),
                                                meta("1/../2"), meta("1?a=b"), arabybot(""), arabybot("a b"), both}) {
      CHECK(whatsapp_alerts_new(&bad, &handle) == ESP_ERR_INVALID_ARG);
    }
    CHECK(whatsapp_alerts_new(nullptr, &handle) == ESP_ERR_INVALID_ARG);
    CHECK(handle == nullptr && locks == 0);
    CHECK(whatsapp_alerts_delete(nullptr) == ESP_ERR_INVALID_ARG);
    CHECK(whatsapp_alerts_send_text(nullptr, kTo, "x", nullptr) == ESP_ERR_INVALID_ARG);
    CHECK(whatsapp_alerts_send_template(nullptr, kTo, "a", "en", nullptr, 0, nullptr) == ESP_ERR_INVALID_ARG);

    answers = {kMetaOk};
    const std::string token(700, 'E');  // as long as Meta's longest, and the config may go away
    whatsapp_alerts_config_t config = meta("1", token.c_str());
    CHECK(whatsapp_alerts_new(&config, &handle) == ESP_OK);
    config.meta_access_token = nullptr;
    asked.clear();
    CHECK(whatsapp_alerts_send_text(handle, kTo, "x", nullptr) == ESP_OK);  // without a result
    SAME(asked[0].headers["Authorization"], "Bearer " + token);
    CHECK(whatsapp_alerts_send_template(handle, kTo, "a", "en", nullptr, 1, nullptr) == ESP_ERR_INVALID_ARG);
    CHECK(whatsapp_alerts_delete(handle) == ESP_OK);
  }

  {  // the quiet time
    Sender whatsapp(meta(), {kMetaOk});
    CHECK(whatsapp.alert(kTo, "a", "en", {"Freezer", "1"}) == ESP_OK);
    CHECK(whatsapp.alert(kTo, "a", "en", {"Freezer", "2"}) == WHATSAPP_ALERTS_ERR_TOO_SOON);
    CHECK(whatsapp.result.http == 0 && whatsapp.result.id[0] == 0);
    CHECK(whatsapp.alert(kTo, "a", "en", {"Door", "2"}) == ESP_OK);
    CHECK(whatsapp.alert("442079460959", "a", "en", {"Freezer", "2"}) == ESP_OK);
    CHECK(whatsapp.alert(kTo, "b", "en", {"Freezer", "2"}) == ESP_OK);
    now += 59000000;
    CHECK(whatsapp.alert(kTo, "a", "en", {"Freezer", "3"}) == WHATSAPP_ALERTS_ERR_TOO_SOON);
    now += 2000000;
    CHECK(whatsapp.alert(kTo, "a", "en", {"Freezer", "3"}) == ESP_OK);
    for (int i = 0; i < 40; ++i) {
      now += 1000;
      CHECK(whatsapp.alert(kTo, "a", "en", {std::to_string(i).c_str()}) == ESP_OK);
    }
    CHECK(whatsapp.alert(kTo, "a", "en", {"39"}) == WHATSAPP_ALERTS_ERR_TOO_SOON);
    CHECK(whatsapp.alert(kTo, "a", "en", {"32"}) == WHATSAPP_ALERTS_ERR_TOO_SOON);  // eight are kept
  }
  {
    whatsapp_alerts_config_t config = meta();
    config.quiet_seconds = -1;
    Sender whatsapp(config, {kMetaOk});
    for (int i = 0; i < 3; ++i) CHECK(whatsapp.text(kTo, "x") == ESP_OK);
  }
  {
    whatsapp_alerts_config_t config = meta();
    config.quiet_seconds = 3600;
    Sender whatsapp(config, {kMetaOk});
    CHECK(whatsapp.text(kTo, "x") == ESP_OK);
    now += 3599000000;
    CHECK(whatsapp.text(kTo, "x") == WHATSAPP_ALERTS_ERR_TOO_SOON);
    now += 2000000;
    CHECK(whatsapp.text(kTo, "x") == ESP_OK);
  }

  {  // refusals
    const struct {
      int status;
      const char* body;
      const char* error;
      esp_err_t want;
    } cases[] = {
        {401, "{\"error\":{\"message\":\"Invalid OAuth access token\",\"type\":\"OAuthException\",\"code\":190,\"fbtrace_id\":\"A\"}}", "Invalid OAuth access token", WHATSAPP_ALERTS_ERR_REFUSED},
        {404, "{\"error\":{\"message\":\"(#132001) Template name does not exist\",\"code\":132001,\"error_data\":{\"message\":\"no\",\"details\":\"x\"}}}", "(#132001) Template name does not exist", WHATSAPP_ALERTS_ERR_REFUSED},
        {401, "{\"success\":false,\"error_code\":\"INVALID_KEY\",\"message\":\"\\u0627\",\"message_en\":\"The API key is wrong or was revoked.\"}", "The API key is wrong or was revoked.", WHATSAPP_ALERTS_ERR_REFUSED},
        {409, "{\"message_en\":\"Still in review\",\"error_code\":\"TEMPLATE_NOT_APPROVED\",\"template_status\":\"PENDING\"}", "Still in review", WHATSAPP_ALERTS_ERR_REFUSED},
        {422, "{\"success\":false,\"error_code\":\"BAD_VALUES\",\"message\":\"x\"}", "BAD_VALUES", WHATSAPP_ALERTS_ERR_REFUSED},
        {400, "{\"error\":{\"message\":\"\\u0645\\u00e9 ok\"}}", "\xD9\x85\xC3\xA9 ok", WHATSAPP_ALERTS_ERR_REFUSED},
        {403, "<html>", "", WHATSAPP_ALERTS_ERR_REFUSED},
        {403, "{\"a\":[}", "", WHATSAPP_ALERTS_ERR_REFUSED},
        {403, "{\"a\":\"\\uZZZZ\"}", "", WHATSAPP_ALERTS_ERR_REFUSED},
        {429, "{\"error\":{\"message\":\"(#80007) Rate limit hit\",\"code\":80007}}", "(#80007) Rate limit hit", WHATSAPP_ALERTS_ERR_BUSY},
        {500, "oh", "", WHATSAPP_ALERTS_ERR_BUSY},
        {200, "{\"ok\":true}", "", WHATSAPP_ALERTS_ERR_UNCERTAIN},
        {200, "", "", WHATSAPP_ALERTS_ERR_UNCERTAIN},
    };
    for (const auto& one : cases) {
      Sender whatsapp(meta(), {{one.status, one.body}});
      CHECK(whatsapp.text(kTo, "x") == one.want);
      SAME(whatsapp.result.error, one.error);
      CHECK(whatsapp.result.http == one.status);
      CHECK(asked.size() == 1);  // Meta is never asked twice for one message
      // Only what may have gone out makes the next one wait.
      CHECK(whatsapp.text(kTo, "x") == (one.want == WHATSAPP_ALERTS_ERR_UNCERTAIN ? WHATSAPP_ALERTS_ERR_TOO_SOON : one.want));
    }
    for (const std::string& body : {std::string(40, '['), "{\"error\":{\"message\":\"" + std::string(100000, 'x') + "\"}}"}) {
      Sender whatsapp(meta(), {{400, body}});
      CHECK(whatsapp.text(kTo, "x") == WHATSAPP_ALERTS_ERR_REFUSED);
    }
  }

  {  // no answer: Meta is not asked again
    Sender whatsapp(meta(), {{}});
    CHECK(whatsapp.text(kTo, "x") == WHATSAPP_ALERTS_ERR_UNCERTAIN);
    CHECK(asked.size() == 1);
  }
  {  // ArabyBot is, with the same reference
    Sender whatsapp(arabybot(), {{}, kOurOk, {503, "{\"success\":false,\"error_code\":\"TRY_AGAIN\"}"}, kOurOk, kOurOk,
                                 {202, "{\"success\":false,\"error_code\":\"UNCERTAIN\",\"id\":5}"}, {429, "{}"}});
    std::string first, second, third;
    CHECK(whatsapp.text(kTo, "a") == ESP_OK);
    CHECK(asked.size() == 2);
    withoutReference(asked[0].body, &first);
    withoutReference(asked[1].body, &second);
    SAME(first, second);
    CHECK(whatsapp.text(kTo, "b") == ESP_OK);
    CHECK(asked.size() == 4);
    CHECK(whatsapp.result.error[0] == 0);  // nothing is left of the first try
    CHECK(whatsapp.text(kTo, "c") == ESP_OK);
    withoutReference(asked[4].body, &third);
    CHECK(third != second);
    CHECK(whatsapp.text(kTo, "d") == WHATSAPP_ALERTS_ERR_UNCERTAIN);
    CHECK(asked.size() == 6);  // 202 is an answer: do not ask again
    CHECK(whatsapp.text(kTo, "e") == WHATSAPP_ALERTS_ERR_BUSY);
    CHECK(asked.size() == 7);
  }

  {  // no connection, and one that breaks in the middle of the request
    Sender whatsapp(meta(), {kMetaOk});
    refusals = 1;
    CHECK(whatsapp.text(kTo, "x") == ESP_ERR_HTTP_CONNECT);
    piece = 50;
    breakAt = 80;
    CHECK(whatsapp.text(kTo, "x") == ESP_ERR_HTTP_WRITE_DATA);
    CHECK(asked.empty());
    breakAt = 0;
    CHECK(whatsapp.text(kTo, "x") == ESP_OK);  // a failed one does not make it wait
  }
  {  // the second try finds no network: the first result stays
    Sender whatsapp(arabybot(), {{503, "{\"error_code\":\"TRY_AGAIN\"}"}});
    lostInThePause = true;
    CHECK(whatsapp.text(kTo, "x") == WHATSAPP_ALERTS_ERR_BUSY);
    SAME(whatsapp.result.error, "TRY_AGAIN");
    CHECK(asked.size() == 1);
    lostInThePause = false;
  }

  for (esp_err_t err : {ESP_OK, WHATSAPP_ALERTS_ERR_TOO_SOON, WHATSAPP_ALERTS_ERR_BAD_NUMBER, WHATSAPP_ALERTS_ERR_BAD_TEXT, WHATSAPP_ALERTS_ERR_REFUSED,
                        WHATSAPP_ALERTS_ERR_BUSY, WHATSAPP_ALERTS_ERR_UNCERTAIN, ESP_ERR_HTTP_CONNECT}) {
    CHECK(strlen(whatsapp_alerts_err_to_str(err)) > 3);
  }

  std::cout << (failures ? "failed\n" : "all passed\n");
  return failures ? 1 : 0;
}
