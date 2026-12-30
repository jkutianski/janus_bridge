#pragma once

#include <esp_err.h>
#include <esp_http_server.h>

namespace bridge::web_auth {

esp_err_t initialize();
void begin_setup();
bool setup_code(char (&code)[9]);
bool authorize(httpd_req_t *request);
bool page_open();
esp_err_t presence(httpd_req_t *request);
esp_err_t page(httpd_req_t *request);
esp_err_t recovery_page(httpd_req_t *request);
esp_err_t script(httpd_req_t *request);
esp_err_t login(httpd_req_t *request);
esp_err_t setup(httpd_req_t *request);
esp_err_t logout(httpd_req_t *request);

}
