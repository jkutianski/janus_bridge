#pragma once

#include <cstdint>
#include <esp_err.h>
#include <esp_http_server.h>

esp_err_t send_embedded_asset(httpd_req_t *request,
                              const uint8_t *start,
                              const uint8_t *end,
                              const char *content_type,
                              bool cacheable,
                              const uint8_t *gzip_start = nullptr,
                              const uint8_t *gzip_end = nullptr);
