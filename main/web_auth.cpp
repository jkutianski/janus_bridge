#include "web_auth.h"
#include "web_assets.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include <cJSON.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
extern "C" {
#include <mbedtls/constant_time.h>
}
#include <mbedtls/pkcs5.h>
#include <mbedtls/platform_util.h>
#include <nvs.h>

#ifdef _MSC_VER
extern const uint8_t auth_html_start[];
extern const uint8_t auth_html_end[];
extern const uint8_t recovery_html_start[];
extern const uint8_t recovery_html_end[];
extern const uint8_t auth_js_start[];
extern const uint8_t auth_js_end[];
extern const uint8_t auth_html_gz_start[];
extern const uint8_t auth_html_gz_end[];
extern const uint8_t recovery_html_gz_start[];
extern const uint8_t recovery_html_gz_end[];
extern const uint8_t auth_js_gz_start[];
extern const uint8_t auth_js_gz_end[];
#else
extern const uint8_t auth_html_start[] asm("_binary_auth_html_start");
extern const uint8_t auth_html_end[] asm("_binary_auth_html_end");
extern const uint8_t recovery_html_start[] asm("_binary_recovery_html_start");
extern const uint8_t recovery_html_end[] asm("_binary_recovery_html_end");
extern const uint8_t auth_js_start[] asm("_binary_auth_js_start");
extern const uint8_t auth_js_end[] asm("_binary_auth_js_end");
extern const uint8_t auth_html_gz_start[] asm("_binary_auth_html_gz_start");
extern const uint8_t auth_html_gz_end[] asm("_binary_auth_html_gz_end");
extern const uint8_t recovery_html_gz_start[] asm("_binary_recovery_html_gz_start");
extern const uint8_t recovery_html_gz_end[] asm("_binary_recovery_html_gz_end");
extern const uint8_t auth_js_gz_start[] asm("_binary_auth_js_gz_start");
extern const uint8_t auth_js_gz_end[] asm("_binary_auth_js_gz_end");
#endif

namespace bridge::web_auth {
namespace {

constexpr char kTag[] = "web-auth";
constexpr char kNamespace[] = "web_auth";
constexpr char kCookieName[] = "__Host-bridge=";
constexpr int64_t kSetupUs = 120LL * 1000000;
constexpr int64_t kSessionUs = 12LL * 60 * 60 * 1000000;
constexpr int64_t kPageLeaseUs = 150LL * 1000000;
constexpr int64_t kFailureWindowUs = 60LL * 1000000;
constexpr unsigned kIterations = 100000;
constexpr unsigned kMaxFailures = 5;

struct Record {
    uint32_t version = 1;
    char username[33]{};
    uint8_t salt[16]{};
    uint8_t verifier[32]{};
};

struct Session {
    char token[65]{};
    int64_t expires = 0;
    struct Page {
        char id[33]{};
        int64_t expires = 0;
        uint32_t sequence = 0;
        bool open = false;
    };
    std::array<Page, 16> pages{};
};

std::mutex mutex;
Record record;
bool initialized = false;
bool configured = false;
uint32_t generation = 0;
char challenge[9]{};
int64_t challenge_expires = 0;
unsigned challenge_failures = 0;
unsigned login_failures = 0;
int64_t login_window_start = 0;
std::array<Session, 4> sessions{};
std::atomic<uint32_t> open_page_count{0};
std::atomic<int64_t> open_page_next_expiry{0};

void recompute_open_pages(int64_t now)
{
    uint32_t count = 0;
    int64_t earliest = 0;
    for (const auto &session : sessions) {
        if (session.expires <= now) continue;
        for (const auto &page : session.pages) {
            if (!page.open || page.expires <= now) continue;
            ++count;
            const int64_t expiry = page.expires < session.expires
                                       ? page.expires : session.expires;
            if (earliest == 0 || expiry < earliest) earliest = expiry;
        }
    }
    open_page_count.store(count);
    open_page_next_expiry.store(earliest);
}

void clear_sessions()
{
    for (auto &session : sessions) {
        mbedtls_platform_zeroize(&session, sizeof(session));
    }
    open_page_count.store(0);
    open_page_next_expiry.store(0);
}

bool valid_username(const char *username)
{
    const size_t length = std::strlen(username);
    if (length == 0 || length > 32) return false;
    for (const char *p = username; *p; ++p) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.')) {
            return false;
        }
    }
    return true;
}

bool valid_password(const char *password)
{
    const size_t length = std::strlen(password);
    return length >= 12 && length <= 128;
}

struct DeriveWork {
    const char *password;
    const uint8_t *salt;
    uint8_t *output;
    SemaphoreHandle_t done;
    int result = -1;
};

void derive_task(void *argument)
{
    auto &work = *static_cast<DeriveWork *>(argument);
    work.result = mbedtls_pkcs5_pbkdf2_hmac_ext(
        MBEDTLS_MD_SHA256, reinterpret_cast<const unsigned char *>(work.password),
        std::strlen(work.password), work.salt, sizeof(Record::salt), kIterations,
        sizeof(Record::verifier), work.output);
    xSemaphoreGive(work.done);
    vTaskDelete(nullptr);
}

bool derive(const char *password, const uint8_t *salt, uint8_t *output)
{
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (!done) return false;
    DeriveWork work{password, salt, output, done};
    // Let idle tasks run while the intentionally expensive KDF executes.
    if (xTaskCreate(derive_task, "web-auth-kdf", 6144, &work, tskIDLE_PRIORITY, nullptr) != pdPASS) {
        vSemaphoreDelete(done);
        return false;
    }
    while (xSemaphoreTake(done, portMAX_DELAY) != pdTRUE) {
        ESP_LOGE(kTag, "Waiting for password derivation failed");
    }
    vSemaphoreDelete(done);
    return work.result == 0;
}

esp_err_t error(httpd_req_t *request, const char *status, const char *message)
{
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, message);
}

bool csrf_ok(httpd_req_t *request)
{
    char value[8]{};
    return httpd_req_get_hdr_value_str(request, "X-Bridge-Request", value, sizeof(value)) == ESP_OK &&
           std::strcmp(value, "1") == 0;
}

struct Body {
    std::vector<char> bytes;
    cJSON *json = nullptr;

    ~Body()
    {
        if (json) {
            cJSON *password = cJSON_GetObjectItemCaseSensitive(json, "password");
            if (cJSON_IsString(password) && password->valuestring) {
                mbedtls_platform_zeroize(password->valuestring, std::strlen(password->valuestring));
            }
            cJSON *code = cJSON_GetObjectItemCaseSensitive(json, "code");
            if (cJSON_IsString(code) && code->valuestring) {
                mbedtls_platform_zeroize(code->valuestring, std::strlen(code->valuestring));
            }
            cJSON_Delete(json);
        }
        if (!bytes.empty()) mbedtls_platform_zeroize(bytes.data(), bytes.size());
    }
};

bool read_body(httpd_req_t *request, Body &body)
{
    if (!csrf_ok(request) || request->content_len <= 0 || request->content_len > 1024) return false;
    char content_type[32]{};
    if (httpd_req_get_hdr_value_str(request, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        std::strcmp(content_type, "application/json") != 0) return false;
    body.bytes.resize(request->content_len + 1, 0);
    size_t read = 0;
    while (read < static_cast<size_t>(request->content_len)) {
        const int n = httpd_req_recv(request, body.bytes.data() + read, request->content_len - read);
        if (n <= 0) return false;
        read += n;
    }
    const char *end = nullptr;
    body.json = cJSON_ParseWithLengthOpts(body.bytes.data(), body.bytes.size(), &end, true);
    return body.json && cJSON_IsObject(body.json);
}

const char *field(cJSON *json, const char *name)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(json, name);
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : nullptr;
}

bool cookie_token(httpd_req_t *request, char (&token)[65])
{
    char cookies[1025]{};
    if (httpd_req_get_hdr_value_str(request, "Cookie", cookies, sizeof(cookies)) != ESP_OK) return false;
    bool found = false;
    for (char *part = cookies; part;) {
        char *next = std::strchr(part, ';');
        if (next) *next++ = '\0';
        while (*part == ' ') ++part;
        if (std::strncmp(part, kCookieName, sizeof(kCookieName) - 1) == 0) {
            const char *value = part + sizeof(kCookieName) - 1;
            if (found || std::strlen(value) != 64) return false;
            std::memcpy(token, value, 64);
            found = true;
        }
        part = next;
    }
    return found;
}

bool session_valid(httpd_req_t *request)
{
    char token[65]{};
    if (!cookie_token(request, token)) return false;
    const int64_t now = esp_timer_get_time();
    std::lock_guard<std::mutex> lock(mutex);
    for (auto &session : sessions) {
        if (session.expires > now && mbedtls_ct_memcmp(session.token, token, 64) == 0) {
            mbedtls_platform_zeroize(token, sizeof(token));
            return true;
        }
    }
    mbedtls_platform_zeroize(token, sizeof(token));
    return false;
}

esp_err_t issue_session(httpd_req_t *request)
{
    uint8_t random[32]{};
    esp_fill_random(random, sizeof(random));
    char token[65]{};
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(random); ++i) {
        token[i * 2] = hex[random[i] >> 4];
        token[i * 2 + 1] = hex[random[i] & 15];
    }
    mbedtls_platform_zeroize(random, sizeof(random));
    {
        std::lock_guard<std::mutex> lock(mutex);
        Session *slot = &sessions[0];
        for (auto &session : sessions) {
            if (session.expires < slot->expires) slot = &session;
        }
        mbedtls_platform_zeroize(slot, sizeof(*slot));
        std::memcpy(slot->token, token, sizeof(token));
        slot->expires = esp_timer_get_time() + kSessionUs;
    }
    char cookie[160]{};
    std::snprintf(cookie, sizeof(cookie), "%s%s; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=43200",
                  kCookieName, token);
    mbedtls_platform_zeroize(token, sizeof(token));
    httpd_resp_set_hdr(request, "Set-Cookie", cookie);
    esp_err_t result = error(request, "200 OK", "{\"ok\":true}");
    mbedtls_platform_zeroize(cookie, sizeof(cookie));
    return result;
}

} // namespace

esp_err_t initialize()
{
    nvs_handle_t handle;
    esp_err_t result = nvs_open(kNamespace, NVS_READONLY, &handle);
    Record loaded{};
    bool has_record = false;
    if (result == ESP_OK) {
        size_t size = sizeof(loaded);
        result = nvs_get_blob(handle, "account", &loaded, &size);
        nvs_close(handle);
        if (result == ESP_OK) {
            if (size != sizeof(loaded) || loaded.version != 1 ||
                !std::memchr(loaded.username, '\0', sizeof(loaded.username)) ||
                !valid_username(loaded.username)) {
                ESP_LOGE(kTag, "Stored web account is invalid");
                return ESP_ERR_INVALID_STATE;
            }
            has_record = true;
        }
    }
    if (result != ESP_OK && result != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(kTag, "Unable to load web account: %s", esp_err_to_name(result));
        return result;
    }
    std::lock_guard<std::mutex> lock(mutex);
    record = loaded;
    configured = has_record;
    initialized = true;
    ++generation;
    challenge_expires = 0;
    challenge_failures = 0;
    login_failures = 0;
    login_window_start = esp_timer_get_time();
    mbedtls_platform_zeroize(challenge, sizeof(challenge));
    clear_sessions();
    return ESP_OK;
}

void begin_setup()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!initialized) {
        ESP_LOGW(kTag, "Web account setup unavailable before authentication initialization");
        return;
    }
    uint32_t value;
    do {
        value = esp_random();
    } while (value >= 4200000000U);
    std::snprintf(challenge, sizeof(challenge), "%08lu", static_cast<unsigned long>(value % 100000000U));
    challenge_expires = esp_timer_get_time() + kSetupUs;
    challenge_failures = 0;
    ESP_LOGI(kTag, "Web account setup opened for two minutes");
}

bool setup_code(char (&code)[9])
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!initialized || challenge_expires <= esp_timer_get_time()) {
        challenge_expires = 0;
        mbedtls_platform_zeroize(challenge, sizeof(challenge));
        return false;
    }
    std::memcpy(code, challenge, sizeof(challenge));
    return true;
}

bool authorize(httpd_req_t *request)
{
    if (!session_valid(request)) {
        if (request->method == HTTP_GET && std::strcmp(request->uri, "/") == 0) {
            httpd_resp_set_status(request, "303 See Other");
            httpd_resp_set_hdr(request, "Location", "/auth");
            httpd_resp_set_hdr(request, "Cache-Control", "no-store");
            httpd_resp_send(request, nullptr, 0);
        } else {
            error(request, "401 Unauthorized", "{\"error\":\"authentication_required\"}");
        }
        return false;
    }
    if (request->method != HTTP_GET && !csrf_ok(request)) {
        error(request, "403 Forbidden", "{\"error\":\"invalid_request\"}");
        return false;
    }
    return true;
}

bool page_open()
{
    const int64_t now = esp_timer_get_time();
    if (open_page_count.load() == 0) return false;
    if (now < open_page_next_expiry.load()) return true;
    std::lock_guard<std::mutex> lock(mutex);
    recompute_open_pages(now);
    return open_page_count.load() != 0;
}

esp_err_t presence(httpd_req_t *request)
{
    Body body;
    if (!read_body(request, body)) {
        return error(request, "400 Bad Request", "{\"error\":\"invalid_request\"}");
    }
    const char *id = field(body.json, "id");
    const cJSON *open = cJSON_GetObjectItemCaseSensitive(body.json, "open");
    const cJSON *sequence = cJSON_GetObjectItemCaseSensitive(body.json, "sequence");
    if (!id || std::strlen(id) != 32 || !cJSON_IsBool(open) ||
        !cJSON_IsNumber(sequence) || sequence->valuedouble < 1 ||
        sequence->valuedouble > 2147483647 || sequence->valuedouble != sequence->valueint) {
        return error(request, "400 Bad Request", "{\"error\":\"invalid_request\"}");
    }
    for (const char *p = id; *p; ++p) {
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'))) {
            return error(request, "400 Bad Request", "{\"error\":\"invalid_request\"}");
        }
    }
    char token[65]{};
    if (!cookie_token(request, token)) {
        return error(request, "401 Unauthorized", "{\"error\":\"authentication_required\"}");
    }
    bool authenticated = false;
    bool stored = false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const int64_t now = esp_timer_get_time();
        for (auto &session : sessions) {
            if (session.expires <= now || mbedtls_ct_memcmp(session.token, token, 64) != 0) continue;
            authenticated = true;
            Session::Page *slot = nullptr;
            for (auto &page : session.pages) {
                if (std::strcmp(page.id, id) == 0) {
                    slot = &page;
                    break;
                }
                if (page.expires <= now && !slot) slot = &page;
            }
            if (slot) {
                if (std::strcmp(slot->id, id) != 0 || slot->expires <= now) {
                    *slot = {};
                    std::memcpy(slot->id, id, 33);
                }
                if (static_cast<uint32_t>(sequence->valueint) > slot->sequence) {
                    slot->sequence = static_cast<uint32_t>(sequence->valueint);
                    slot->open = cJSON_IsTrue(open);
                    slot->expires = now + kPageLeaseUs;
                }
                stored = true;
            }
            break;
        }
        recompute_open_pages(now);
    }
    mbedtls_platform_zeroize(token, sizeof(token));
    if (!authenticated) return error(request, "401 Unauthorized", "{\"error\":\"authentication_required\"}");
    if (!stored) return error(request, "503 Service Unavailable", "{\"error\":\"presence_capacity\"}");
    return error(request, "200 OK", "{\"ok\":true}");
}

esp_err_t page(httpd_req_t *request)
{
    return send_embedded_asset(request, auth_html_start, auth_html_end,
                               "text/html; charset=utf-8", false,
                               auth_html_gz_start, auth_html_gz_end);
}

esp_err_t recovery_page(httpd_req_t *request)
{
    return send_embedded_asset(request, recovery_html_start, recovery_html_end,
                               "text/html; charset=utf-8", false,
                               recovery_html_gz_start, recovery_html_gz_end);
}

esp_err_t script(httpd_req_t *request)
{
    return send_embedded_asset(request, auth_js_start, auth_js_end,
                               "application/javascript", true,
                               auth_js_gz_start, auth_js_gz_end);
}

esp_err_t login(httpd_req_t *request)
{
    Body body;
    if (!read_body(request, body)) {
        error(request, "400 Bad Request", "{\"error\":\"invalid_request\"}");
        return ESP_FAIL;
    }
    const char *username = field(body.json, "username");
    const char *password = field(body.json, "password");
    if (!username || !password || !valid_username(username) || !valid_password(password)) {
        return error(request, "400 Bad Request", "{\"error\":\"invalid_credentials\"}");
    }
    Record saved{};
    uint32_t saved_generation;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const int64_t now = esp_timer_get_time();
        if (now - login_window_start >= kFailureWindowUs) {
            login_failures = 0;
            login_window_start = now;
        }
        if (login_failures >= kMaxFailures) return error(request, "429 Too Many Requests", "{\"error\":\"try_later\"}");
        if (!configured) return error(request, "401 Unauthorized", "{\"error\":\"invalid_credentials\"}");
        saved = record;
        saved_generation = generation;
    }
    uint8_t derived[sizeof(saved.verifier)]{};
    const bool success = derive(password, saved.salt, derived);
    const bool matches = success && std::strcmp(username, saved.username) == 0 &&
                         mbedtls_ct_memcmp(derived, saved.verifier, sizeof(derived)) == 0;
    mbedtls_platform_zeroize(derived, sizeof(derived));
    mbedtls_platform_zeroize(&saved, sizeof(saved));
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!success) {
            ESP_LOGE(kTag, "Password verification failed");
            return error(request, "500 Internal Server Error", "{\"error\":\"verification_failed\"}");
        }
        if (!matches || saved_generation != generation) {
            ++login_failures;
            return error(request, "401 Unauthorized", "{\"error\":\"invalid_credentials\"}");
        }
        login_failures = 0;
    }
    return issue_session(request);
}

esp_err_t setup(httpd_req_t *request)
{
    Body body;
    if (!read_body(request, body)) {
        error(request, "400 Bad Request", "{\"error\":\"invalid_request\"}");
        return ESP_FAIL;
    }
    const char *username = field(body.json, "username");
    const char *password = field(body.json, "password");
    const char *code = field(body.json, "code");
    if (!username || !password || !code || !valid_username(username) || !valid_password(password) ||
        std::strlen(code) != 8) {
        return error(request, "400 Bad Request", "{\"error\":\"invalid_input\"}");
    }
    char expected[9]{};
    int64_t expires;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (challenge_expires <= esp_timer_get_time()) return error(request, "403 Forbidden", "{\"error\":\"setup_closed\"}");
        if (mbedtls_ct_memcmp(code, challenge, 8) != 0) {
            if (++challenge_failures >= kMaxFailures) {
                challenge_expires = 0;
                mbedtls_platform_zeroize(challenge, sizeof(challenge));
            }
            return error(request, "403 Forbidden", "{\"error\":\"invalid_code\"}");
        }
        std::memcpy(expected, challenge, sizeof(expected));
        expires = challenge_expires;
    }
    Record updated{};
    std::memcpy(updated.username, username, std::strlen(username) + 1);
    esp_fill_random(updated.salt, sizeof(updated.salt));
    if (!derive(password, updated.salt, updated.verifier)) {
        mbedtls_platform_zeroize(&updated, sizeof(updated));
        ESP_LOGE(kTag, "Unable to derive password verifier");
        return error(request, "500 Internal Server Error", "{\"error\":\"setup_failed\"}");
    }
    esp_err_t result;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (challenge_expires != expires || challenge_expires <= esp_timer_get_time() ||
            mbedtls_ct_memcmp(expected, challenge, 8) != 0) {
            mbedtls_platform_zeroize(&updated, sizeof(updated));
            mbedtls_platform_zeroize(expected, sizeof(expected));
            return error(request, "403 Forbidden", "{\"error\":\"setup_closed\"}");
        }
        nvs_handle_t handle;
        result = nvs_open(kNamespace, NVS_READWRITE, &handle);
        if (result == ESP_OK) {
            result = nvs_set_blob(handle, "account", &updated, sizeof(updated));
            if (result == ESP_OK) result = nvs_commit(handle);
            nvs_close(handle);
        }
        if (result == ESP_OK) {
            record = updated;
            configured = true;
            ++generation;
            clear_sessions();
            challenge_expires = 0;
            mbedtls_platform_zeroize(challenge, sizeof(challenge));
            login_failures = 0;
        }
    }
    mbedtls_platform_zeroize(&updated, sizeof(updated));
    mbedtls_platform_zeroize(expected, sizeof(expected));
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "Unable to persist web account: %s", esp_err_to_name(result));
        return error(request, "500 Internal Server Error", "{\"error\":\"setup_failed\"}");
    }
    return error(request, "200 OK", "{\"ok\":true}");
}

esp_err_t logout(httpd_req_t *request)
{
    char token[65]{};
    if (cookie_token(request, token)) {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto &session : sessions) {
            if (mbedtls_ct_memcmp(session.token, token, 64) == 0) {
                mbedtls_platform_zeroize(&session, sizeof(session));
            }
        }
        recompute_open_pages(esp_timer_get_time());
    }
    mbedtls_platform_zeroize(token, sizeof(token));
    httpd_resp_set_hdr(request, "Set-Cookie",
                       "__Host-bridge=; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=0");
    return error(request, "200 OK", "{\"ok\":true}");
}

} // namespace bridge::web_auth
