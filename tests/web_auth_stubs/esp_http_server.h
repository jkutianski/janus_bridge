#pragma once

#include "esp_err.h"
#include <map>
#include <string>

enum httpd_method_t { HTTP_GET, HTTP_POST, HTTP_DELETE };
struct httpd_req_t {
    httpd_method_t method = HTTP_GET;
    size_t content_len = 0;
    const char *uri = "/";
    std::map<std::string, std::string> headers;
    std::string input;
    size_t input_offset = 0;
    std::string status;
    std::map<std::string, std::string> response_headers;
    std::string output;
};

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *request, const char *field, char *out, size_t size);
int httpd_req_recv(httpd_req_t *request, char *buffer, size_t size);
esp_err_t httpd_resp_set_status(httpd_req_t *request, const char *status);
esp_err_t httpd_resp_set_type(httpd_req_t *request, const char *type);
esp_err_t httpd_resp_set_hdr(httpd_req_t *request, const char *field, const char *value);
esp_err_t httpd_resp_sendstr(httpd_req_t *request, const char *text);
esp_err_t httpd_resp_send(httpd_req_t *request, const char *data, int length);
