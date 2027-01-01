#include "web_assets.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

esp_err_t send_embedded_asset(httpd_req_t *request,
                              const uint8_t *start,
                              const uint8_t *end,
                              const char *content_type,
                              bool cacheable,
                              const uint8_t *gzip_start,
                              const uint8_t *gzip_end)
{
    httpd_resp_set_type(request, content_type);
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(request, "Content-Security-Policy", "frame-ancestors 'none'");
    httpd_resp_set_hdr(request, "Vary", "Accept-Encoding");

    const uint8_t *body_start = start;
    const uint8_t *body_end = end;
    char accept_encoding[128]{};
    if (gzip_start && gzip_end && gzip_end > gzip_start &&
        httpd_req_get_hdr_value_str(request, "Accept-Encoding", accept_encoding,
                                    sizeof(accept_encoding)) == ESP_OK &&
        std::strstr(accept_encoding, "gzip")) {
        body_start = gzip_start;
        body_end = gzip_end;
        httpd_resp_set_hdr(request, "Content-Encoding", "gzip");
    }

    if (!cacheable) {
        httpd_resp_set_hdr(request, "Cache-Control", "no-cache");
        return httpd_resp_send(request,
                               reinterpret_cast<const char *>(body_start),
                               body_end - body_start);
    }

    uint32_t hash = 2166136261u;
    for (const uint8_t *byte = body_start; byte < body_end; ++byte) {
        hash ^= *byte;
        hash *= 16777619u;
    }
    char etag[24];
    snprintf(etag, sizeof(etag), "\"%08" PRIx32 "-%u\"",
             hash, static_cast<unsigned>(body_end - body_start));
    httpd_resp_set_hdr(request, "ETag", etag);
    httpd_resp_set_hdr(request, "Cache-Control",
                       "public, max-age=86400, must-revalidate");

    char if_none_match[128]{};
    if (httpd_req_get_hdr_value_str(request, "If-None-Match", if_none_match,
                                    sizeof(if_none_match)) == ESP_OK &&
        std::strcmp(if_none_match, etag) == 0) {
        httpd_resp_set_status(request, "304 Not Modified");
        return httpd_resp_send(request, nullptr, 0);
    }
    return httpd_resp_send(request,
                           reinterpret_cast<const char *>(body_start),
                           body_end - body_start);
}
