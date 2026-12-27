#include "web_auth.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <nvs.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

extern const uint8_t auth_html_start[] = { 'a' };
extern const uint8_t auth_html_end[] = { 'b' };
extern const uint8_t recovery_html_start[] = { 'a' };
extern const uint8_t recovery_html_end[] = { 'b' };
extern const uint8_t auth_js_start[] = { 'a' };
extern const uint8_t auth_js_end[] = { 'b' };

namespace {
int64_t now_us = 1000000;
uint32_t random_state = 123456789;
std::vector<uint8_t> stored;
std::vector<uint8_t> pending;
bool fail_commit = false;
bool fail_task = false;

httpd_req_t post(const char *uri, const std::string &body)
{
    httpd_req_t request;
    request.method = HTTP_POST;
    request.uri = uri;
    request.input = body;
    request.content_len = static_cast<int>(body.size());
    request.headers["Content-Type"] = "application/json";
    request.headers["X-Bridge-Request"] = "1";
    return request;
}

std::string setup_body(const char *code, const char *password = "example-password-1")
{
    return std::string("{\"username\":\"admin\",\"password\":\"") + password +
           "\",\"code\":\"" + code + "\"}";
}

std::string login_body(const char *password = "example-password-1")
{
    return std::string("{\"username\":\"admin\",\"password\":\"") + password + "\"}";
}

std::string cookie_of(const httpd_req_t &request)
{
    const auto &cookie = request.response_headers.at("Set-Cookie");
    assert(cookie.find("Secure; HttpOnly; SameSite=Strict") != std::string::npos);
    return cookie.substr(0, cookie.find(';'));
}

httpd_req_t authenticated(const std::string &cookie, httpd_method_t method = HTTP_GET)
{
    httpd_req_t request;
    request.method = method;
    request.headers["Cookie"] = cookie;
    request.headers["X-Bridge-Request"] = "1";
    return request;
}

void check_status(const httpd_req_t &request, const char *status)
{
    assert(request.status == status);
}
}

const char *esp_err_to_name(esp_err_t) { return "test error"; }
int64_t esp_timer_get_time() { return now_us; }
uint32_t esp_random()
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}
void esp_fill_random(void *buffer, size_t length)
{
    auto *bytes = static_cast<uint8_t *>(buffer);
    for (size_t i = 0; i < length; ++i) bytes[i] = static_cast<uint8_t>(esp_random());
}
SemaphoreHandle_t xSemaphoreCreateBinary() { return new bool(false); }
BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, unsigned) { return *semaphore ? pdTRUE : 0; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore) { *semaphore = true; return pdTRUE; }
void vSemaphoreDelete(SemaphoreHandle_t semaphore) { delete semaphore; }
BaseType_t xTaskCreate(TaskFunction_t function, const char *, unsigned, void *argument, unsigned, void *)
{
    if (fail_task) return 0;
    function(argument);
    return pdPASS;
}
void vTaskDelete(void *) {}

esp_err_t nvs_open(const char *, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    if (mode == NVS_READONLY && stored.empty()) return ESP_ERR_NVS_NOT_FOUND;
    *handle = 1;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t, const char *, void *value, size_t *length)
{
    if (stored.empty()) return ESP_ERR_NVS_NOT_FOUND;
    if (*length < stored.size()) return ESP_FAIL;
    std::memcpy(value, stored.data(), stored.size());
    *length = stored.size();
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char *, const void *value, size_t length)
{
    const auto *bytes = static_cast<const uint8_t *>(value);
    pending.assign(bytes, bytes + length);
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t)
{
    if (fail_commit) return ESP_FAIL;
    stored = pending;
    return ESP_OK;
}
void nvs_close(nvs_handle_t) {}

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *request, const char *field, char *out, size_t size)
{
    auto it = request->headers.find(field);
    if (it == request->headers.end() || it->second.size() + 1 > size) return ESP_FAIL;
    std::memcpy(out, it->second.c_str(), it->second.size() + 1);
    return ESP_OK;
}
int httpd_req_recv(httpd_req_t *request, char *buffer, size_t size)
{
    const size_t remaining = request->input.size() - request->input_offset;
    const size_t count = std::min(size, remaining);
    std::memcpy(buffer, request->input.data() + request->input_offset, count);
    request->input_offset += count;
    return static_cast<int>(count);
}
esp_err_t httpd_resp_set_status(httpd_req_t *request, const char *status)
{
    request->status = status;
    return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t *, const char *) { return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *request, const char *field, const char *value)
{
    request->response_headers[field] = value;
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *request, const char *text)
{
    request->output = text;
    return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *request, const char *data, int length)
{
    if (data && length > 0) request->output.assign(data, length);
    return ESP_OK;
}

int main()
{
    using namespace bridge::web_auth;
    assert(initialize() == ESP_OK);
    auto unauthed = authenticated("");
    assert(!authorize(&unauthed));
    check_status(unauthed, "303 See Other");
    assert(unauthed.response_headers.at("Location") == "/auth");
    unauthed.uri = "/api/devices";
    assert(!authorize(&unauthed));
    check_status(unauthed, "401 Unauthorized");

    auto closed = post("/api/auth/setup", setup_body("00000000"));
    setup(&closed);
    check_status(closed, "403 Forbidden");
    begin_setup();
    char code[9]{};
    assert(setup_code(code));
    assert(std::strlen(code) == 8);

    auto bad_csrf = post("/api/auth/setup", setup_body(code));
    bad_csrf.headers.erase("X-Bridge-Request");
    assert(setup(&bad_csrf) == ESP_FAIL);
    check_status(bad_csrf, "400 Bad Request");
    assert(stored.empty());
    auto short_password = post("/api/auth/setup", setup_body(code, "short"));
    setup(&short_password);
    check_status(short_password, "400 Bad Request");
    assert(stored.empty());

    fail_task = true;
    auto failed_derivation = post("/api/auth/setup", setup_body(code));
    setup(&failed_derivation);
    check_status(failed_derivation, "500 Internal Server Error");
    assert(stored.empty());
    fail_task = false;
    auto save = post("/api/auth/setup", setup_body(code));
    setup(&save);
    check_status(save, "200 OK");
    assert(!stored.empty());
    const std::string password = "example-password-1";
    assert(std::search(stored.begin(), stored.end(), password.begin(), password.end()) == stored.end());
    assert(!setup_code(code));
    auto no_second_setup = post("/api/auth/setup", setup_body("00000000"));
    setup(&no_second_setup);
    check_status(no_second_setup, "403 Forbidden");

    auto wrong = post("/api/auth/login", login_body("wrong-password-1"));
    login(&wrong);
    check_status(wrong, "401 Unauthorized");
    auto login_request = post("/api/auth/login", login_body());
    login(&login_request);
    check_status(login_request, "200 OK");
    const std::string original_cookie = cookie_of(login_request);
    auto protected_request = authenticated(original_cookie);
    assert(authorize(&protected_request));
    auto without_csrf = authenticated(original_cookie, HTTP_POST);
    without_csrf.headers.erase("X-Bridge-Request");
    assert(!authorize(&without_csrf));
    check_status(without_csrf, "403 Forbidden");
    auto duplicate_cookie = authenticated(original_cookie + "; " + original_cookie);
    assert(!authorize(&duplicate_cookie));

    begin_setup();
    assert(setup_code(code));
    const auto old_record = stored;
    fail_commit = true;
    auto failed_save = post("/api/auth/setup", setup_body(code, "example-password-2"));
    setup(&failed_save);
    check_status(failed_save, "500 Internal Server Error");
    assert(stored == old_record);
    assert(authorize(&protected_request));
    fail_commit = false;
    auto recover = post("/api/auth/setup", setup_body(code, "example-password-2"));
    setup(&recover);
    check_status(recover, "200 OK");
    assert(!authorize(&protected_request));
    auto old_login = post("/api/auth/login", login_body());
    login(&old_login);
    check_status(old_login, "401 Unauthorized");
    auto new_login = post("/api/auth/login", login_body("example-password-2"));
    login(&new_login);
    check_status(new_login, "200 OK");
    const std::string new_cookie = cookie_of(new_login);
    auto active = authenticated(new_cookie, HTTP_POST);
    assert(authorize(&active));
    logout(&active);
    assert(!authorize(&active));

    assert(initialize() == ESP_OK);
    auto persisted_login = post("/api/auth/login", login_body("example-password-2"));
    login(&persisted_login);
    check_status(persisted_login, "200 OK");
    auto expiring = authenticated(cookie_of(persisted_login));
    now_us += 12LL * 60 * 60 * 1000000;
    assert(!authorize(&expiring));

    begin_setup();
    assert(setup_code(code));
    now_us += 120LL * 1000000;
    assert(!setup_code(code));
    auto expired = post("/api/auth/setup", setup_body("00000000"));
    setup(&expired);
    check_status(expired, "403 Forbidden");
    begin_setup();
    assert(setup_code(code));
    const char *wrong_code = std::strcmp(code, "00000000") ? "00000000" : "00000001";
    for (int i = 0; i < 5; ++i) {
        auto attempt = post("/api/auth/setup", setup_body(wrong_code));
        setup(&attempt);
        check_status(attempt, "403 Forbidden");
    }
    assert(!setup_code(code));

    now_us += 61LL * 1000000;
    for (int i = 0; i < 5; ++i) {
        auto attempt = post("/api/auth/login", login_body("wrong-password-1"));
        login(&attempt);
        check_status(attempt, "401 Unauthorized");
    }
    auto limited = post("/api/auth/login", login_body("example-password-2"));
    login(&limited);
    check_status(limited, "429 Too Many Requests");
    now_us += 61LL * 1000000;
    auto after_limit = post("/api/auth/login", login_body("example-password-2"));
    login(&after_limit);
    check_status(after_limit, "200 OK");
}
