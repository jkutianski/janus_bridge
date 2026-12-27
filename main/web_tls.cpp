#include "web_tls.h"

#include <cstring>
#include <vector>

#include <esp_log.h>
#include <esp_netif.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/x509_crt.h>
#include <nvs.h>

namespace {

constexpr char kTag[] = "tuya-web-tls";
constexpr size_t kPemCapacity = 4096;
std::vector<unsigned char> certificate;
std::vector<unsigned char> private_key;

esp_err_t read_pem(nvs_handle_t storage, const char *name, std::vector<unsigned char> &pem)
{
    size_t size = 0;
    esp_err_t err = nvs_get_str(storage, name, nullptr, &size);
    if (err != ESP_OK) return err;
    if (size < 2 || size > kPemCapacity) return ESP_ERR_INVALID_SIZE;
    pem.resize(size);
    return nvs_get_str(storage, name, reinterpret_cast<char *>(pem.data()), &size);
}

int generate_certificate()
{
    mbedtls_pk_context key;
    mbedtls_x509write_cert cert;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context random;
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&cert);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&random);

    int result = [&]() {
        constexpr unsigned char personalization[] = "Janus HTTPS certificate";
        int err = mbedtls_ctr_drbg_seed(&random, mbedtls_entropy_func, &entropy,
                                       personalization, sizeof(personalization) - 1);
        if (err != 0) return err;
        err = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
        if (err != 0) return err;
        err = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key),
                                 mbedtls_ctr_drbg_random, &random);
        if (err != 0) return err;

        unsigned char serial[16];
        err = mbedtls_ctr_drbg_random(&random, serial, sizeof(serial));
        if (err != 0) return err;
        serial[0] = (serial[0] & 0x7f) | 1;
        mbedtls_x509write_crt_set_version(&cert, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&cert, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&cert, &key);
        mbedtls_x509write_crt_set_issuer_key(&cert, &key);
        err = mbedtls_x509write_crt_set_serial_raw(&cert, serial, sizeof(serial));
        if (err != 0) return err;
        err = mbedtls_x509write_crt_set_subject_name(&cert, "CN=Janus Bridge");
        if (err != 0) return err;
        err = mbedtls_x509write_crt_set_issuer_name(&cert, "CN=Janus Bridge");
        if (err != 0) return err;
        // The bridge can start before its clock has been synchronized.
        err = mbedtls_x509write_crt_set_validity(&cert, "20240101000000", "20540101000000");
        if (err != 0) return err;
        err = mbedtls_x509write_crt_set_basic_constraints(&cert, 0, -1);
        if (err != 0) return err;
        err = mbedtls_x509write_crt_set_key_usage(&cert, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
        if (err != 0) return err;

        unsigned char dns[] = "janus.local";
        mbedtls_x509_san_list dns_san = {};
        dns_san.node.type = MBEDTLS_X509_SAN_DNS_NAME;
        dns_san.node.san.unstructured_name.p = dns;
        dns_san.node.san.unstructured_name.len = sizeof(dns) - 1;
        mbedtls_x509_san_list ip_san = {};
        esp_netif_ip_info_t ip = {};
        esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (station && esp_netif_get_ip_info(station, &ip) == ESP_OK && ip.ip.addr != 0) {
            ip_san.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
            ip_san.node.san.unstructured_name.p = reinterpret_cast<unsigned char *>(&ip.ip.addr);
            ip_san.node.san.unstructured_name.len = sizeof(ip.ip.addr);
            dns_san.next = &ip_san;
        }
        err = mbedtls_x509write_crt_set_subject_alternative_name(&cert, &dns_san);
        if (err != 0) return err;

        certificate.resize(kPemCapacity);
        private_key.resize(kPemCapacity);
        err = mbedtls_pk_write_key_pem(&key, private_key.data(), private_key.size());
        if (err != 0) return err;
        err = mbedtls_x509write_crt_pem(&cert, certificate.data(), certificate.size(),
                                      mbedtls_ctr_drbg_random, &random);
        if (err != 0) return err;
        certificate.resize(std::strlen(reinterpret_cast<const char *>(certificate.data())) + 1);
        private_key.resize(std::strlen(reinterpret_cast<const char *>(private_key.data())) + 1);
        return 0;
    }();

    mbedtls_ctr_drbg_free(&random);
    mbedtls_entropy_free(&entropy);
    mbedtls_x509write_crt_free(&cert);
    mbedtls_pk_free(&key);
    return result;
}

} // namespace

esp_err_t tuya_web_tls_configure(httpd_ssl_config_t &config)
{
    nvs_handle_t storage;
    esp_err_t err = nvs_open("web_tls", NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to open TLS storage: %s", esp_err_to_name(err));
        return err;
    }
    esp_err_t cert_err = read_pem(storage, "certificate", certificate);
    esp_err_t key_err = read_pem(storage, "private_key", private_key);
    if (cert_err == ESP_ERR_NVS_NOT_FOUND && key_err == ESP_ERR_NVS_NOT_FOUND) {
        int result = generate_certificate();
        if (result != 0) {
            ESP_LOGE(kTag, "Unable to generate TLS certificate: -0x%x", -result);
            err = ESP_FAIL;
        } else {
            err = nvs_set_str(storage, "certificate", reinterpret_cast<const char *>(certificate.data()));
            if (err == ESP_OK) err = nvs_set_str(storage, "private_key", reinterpret_cast<const char *>(private_key.data()));
            if (err == ESP_OK) err = nvs_commit(storage);
        }
    } else if (cert_err != ESP_OK || key_err != ESP_OK) {
        ESP_LOGE(kTag, "Unable to load TLS identity: certificate=%s key=%s",
                 esp_err_to_name(cert_err), esp_err_to_name(key_err));
        err = cert_err != ESP_OK ? cert_err : key_err;
    }
    nvs_close(storage);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "TLS identity unavailable: %s", esp_err_to_name(err));
        mbedtls_platform_zeroize(private_key.data(), private_key.size());
        private_key.clear();
        return err;
    }

    config.servercert = certificate.data();
    config.servercert_len = certificate.size();
    config.prvtkey_pem = private_key.data();
    config.prvtkey_len = private_key.size();
    return ESP_OK;
}
