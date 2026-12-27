#pragma once

#include <esp_err.h>
#include <esp_http_server.h>

namespace bridge::ota {

esp_err_t start_validation(bool &pending);
void finish_validation(bool success);
esp_err_t status(httpd_req_t *request);
esp_err_t upload(httpd_req_t *request);

}
