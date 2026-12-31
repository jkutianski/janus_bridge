#include "tuya_protocol.h"

#include <cstring>
#include <esp_random.h>
#include <mbedtls/aes.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>

namespace tuya {
namespace {

constexpr uint32_t PREFIX_55AA = 0x000055AAu;
constexpr uint32_t SUFFIX_55AA = 0x0000AA55u;
constexpr uint32_t PREFIX_6699 = 0x00006699u;
constexpr uint32_t SUFFIX_6699 = 0x00009966u;
constexpr size_t MAX_FRAME_SIZE = 64 * 1024;

void append_u16(std::vector<uint8_t> &out, uint16_t value)
{
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

void append_u32(std::vector<uint8_t> &out, uint32_t value)
{
    out.push_back(static_cast<uint8_t>(value >> 24));
    out.push_back(static_cast<uint8_t>(value >> 16));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

uint32_t read_u32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

bool pad_pkcs7(std::vector<uint8_t> &plain)
{
    size_t pad = 16 - (plain.size() % 16);
    if (pad == 0 || pad > 16) {
        return false;
    }
    plain.insert(plain.end(), pad, pad);
    return true;
}

bool aes_ecb_encrypt(const uint8_t key[16],
                     const std::vector<uint8_t> &plain,
                     std::vector<uint8_t> &cipher)
{
    std::vector<uint8_t> input = plain;
    if (!pad_pkcs7(input)) {
        return false;
    }

    cipher.resize(input.size());
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    int result = mbedtls_aes_setkey_enc(&ctx, key, 128);
    for (size_t i = 0; result == 0 && i < input.size(); i += 16) {
        result = mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT,
                                       input.data() + i,
                                       cipher.data() + i);
    }
    mbedtls_aes_free(&ctx);
    return result == 0;
}

bool aes_ecb_decrypt(const uint8_t key[16],
                     const std::vector<uint8_t> &cipher,
                     std::vector<uint8_t> &plain)
{
    if (cipher.empty() || cipher.size() % 16 != 0) {
        return false;
    }

    plain.resize(cipher.size());
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    int result = mbedtls_aes_setkey_dec(&ctx, key, 128);
    for (size_t i = 0; result == 0 && i < cipher.size(); i += 16) {
        result = mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_DECRYPT,
                                       cipher.data() + i,
                                       plain.data() + i);
    }
    mbedtls_aes_free(&ctx);
    if (result != 0) {
        plain.clear();
        return false;
    }

    uint8_t padding = plain.back();
    if (padding == 0 || padding > 16 || padding > plain.size()) {
        plain.clear();
        return false;
    }
    plain.resize(plain.size() - padding);
    return true;
}

uint32_t crc32(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (uint32_t bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return crc ^ 0xffffffffu;
}

void hmac_sha256(const uint8_t *key, size_t key_length,
                 const uint8_t *data, size_t data_length,
                 uint8_t out[32])
{
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                    key, key_length, data, data_length, out);
}

bool constant_time_equal(const uint8_t *a, const uint8_t *b, size_t length)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < length; ++i) {
        diff |= a[i] ^ b[i];
    }
    return diff == 0;
}

std::vector<uint8_t> version_header(ProtocolVersion version)
{
    const char *text = version == ProtocolVersion::V35 ? "3.5" :
                       version == ProtocolVersion::V34 ? "3.4" : "3.3";
    std::vector<uint8_t> header(text, text + 3);
    header.resize(15, 0);
    return header;
}

bool needs_version_header(uint32_t command)
{
    switch (command) {
    case CMD_SESS_KEY_NEG_START:
    case CMD_SESS_KEY_NEG_RESP:
    case CMD_SESS_KEY_NEG_FINISH:
    case CMD_HEART_BEAT:
    case CMD_DP_QUERY:
    case CMD_DP_QUERY_NEW:
        return false;
    default:
        return true;
    }
}

} // namespace

Codec::Codec(ProtocolVersion version, const uint8_t (&local_key)[16])
    : version_(version)
{
    memcpy(real_key_, local_key, 16);
    memcpy(key_, local_key, 16);
}

Codec::~Codec()
{
    mbedtls_platform_zeroize(real_key_, sizeof(real_key_));
    mbedtls_platform_zeroize(key_, sizeof(key_));
    mbedtls_platform_zeroize(local_nonce_, sizeof(local_nonce_));
    mbedtls_platform_zeroize(remote_nonce_, sizeof(remote_nonce_));
}

std::vector<uint8_t> Codec::encode55(uint32_t sequence,
                                     uint32_t command,
                                     const std::string &payload,
                                     bool use_hmac)
{
    std::vector<uint8_t> payload_bytes(payload.begin(), payload.end());

    if (version_ == ProtocolVersion::V34 && needs_version_header(command)) {
        std::vector<uint8_t> header = version_header(version_);
        payload_bytes.insert(payload_bytes.begin(), header.begin(), header.end());
    }
    std::vector<uint8_t> encrypted;
    if (!aes_ecb_encrypt(key_, payload_bytes, encrypted)) {
        return {};
    }
    if (version_ == ProtocolVersion::V33 && needs_version_header(command)) {
        std::vector<uint8_t> header = version_header(version_);
        encrypted.insert(encrypted.begin(), header.begin(), header.end());
    }

    std::vector<uint8_t> raw;
    raw.reserve(16 + encrypted.size() + (use_hmac ? 36 : 8));
    append_u32(raw, PREFIX_55AA);
    append_u32(raw, sequence);
    append_u32(raw, command);
    append_u32(raw, static_cast<uint32_t>(encrypted.size() + (use_hmac ? 36 : 8)));
    raw.insert(raw.end(), encrypted.begin(), encrypted.end());

    if (use_hmac) {
        uint8_t mac[32];
        hmac_sha256(key_, 16, raw.data(), raw.size(), mac);
        raw.insert(raw.end(), mac, mac + 32);
    } else {
        append_u32(raw, crc32(raw.data(), raw.size()));
    }
    append_u32(raw, SUFFIX_55AA);
    return raw;
}

std::vector<uint8_t> Codec::encode35(uint32_t sequence,
                                     uint32_t command,
                                     const std::string &payload)
{
    std::vector<uint8_t> payload_bytes(payload.begin(), payload.end());
    if (needs_version_header(command)) {
        std::vector<uint8_t> header = version_header(version_);
        payload_bytes.insert(payload_bytes.begin(), header.begin(), header.end());
    }

    uint8_t iv[12];
    esp_fill_random(iv, sizeof(iv));

    std::vector<uint8_t> header;
    append_u32(header, PREFIX_6699);
    append_u16(header, 0);
    append_u32(header, sequence);
    append_u32(header, command);
    append_u32(header, static_cast<uint32_t>(payload_bytes.size() + 28));

    std::vector<uint8_t> cipher(payload_bytes.size());
    uint8_t tag[16];
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    int result = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key_, 128);
    if (result == 0) {
        result = mbedtls_gcm_crypt_and_tag(
            &ctx, MBEDTLS_GCM_ENCRYPT, payload_bytes.size(),
            iv, sizeof(iv), header.data() + 4, header.size() - 4,
            payload_bytes.data(), cipher.data(), sizeof(tag), tag);
    }
    mbedtls_gcm_free(&ctx);
    if (result != 0) {
        return {};
    }

    std::vector<uint8_t> frame = header;
    frame.insert(frame.end(), iv, iv + sizeof(iv));
    frame.insert(frame.end(), cipher.begin(), cipher.end());
    frame.insert(frame.end(), tag, tag + sizeof(tag));
    append_u32(frame, SUFFIX_6699);
    return frame;
}

std::vector<uint8_t> Codec::encode(uint32_t command,
                                   const std::string &payload,
                                   uint32_t sequence)
{
    if (version_ == ProtocolVersion::V35) {
        return encode35(sequence, command, payload);
    }
    if (version_ == ProtocolVersion::V34) {
        return encode55(sequence, command, payload, true);
    }
    return encode55(sequence, command, payload, false);
}

DecodedFrame Codec::decode(const std::vector<uint8_t> &frame)
{
    DecodedFrame result;
    if (frame.size() < 4) {
        return result;
    }

    uint32_t prefix = read_u32(frame.data());
    if (prefix == PREFIX_55AA) {
        if (frame.size() < 16) {
            return result;
        }

        result.sequence = read_u32(frame.data() + 4);
        result.command = read_u32(frame.data() + 8);
        uint32_t length = read_u32(frame.data() + 12);
        if (length > MAX_FRAME_SIZE) {
            return result;
        }
        size_t frame_end = 16 + length;
        if (frame.size() < frame_end) {
            return result;
        }

        bool use_hmac = version_ != ProtocolVersion::V33;
        size_t trailer = use_hmac ? 36 : 8;
        if (length < 4 + trailer) {
            return result;
        }

        size_t check_end = frame_end - trailer;
        if (use_hmac) {
            uint8_t mac[32];
            hmac_sha256(key_, 16, frame.data(), check_end, mac);
            if (!constant_time_equal(mac, frame.data() + check_end, 32)) {
                return result;
            }
        } else {
            uint32_t stored = read_u32(frame.data() + check_end);
            if (crc32(frame.data(), check_end) != stored) {
                return result;
            }
        }

        result.retcode = read_u32(frame.data() + 16);
        std::vector<uint8_t> encrypted(
            frame.begin() + 20,
            frame.begin() + check_end);

        if (version_ == ProtocolVersion::V33) {
            if (encrypted.size() >= 15 &&
                memcmp(encrypted.data(), "3.3", 3) == 0) {
                encrypted.erase(encrypted.begin(), encrypted.begin() + 15);
            }
        }

        std::vector<uint8_t> plain;
        if (!encrypted.empty() &&
            !aes_ecb_decrypt(key_, encrypted, plain)) {
            return result;
        }
        if (version_ == ProtocolVersion::V34 &&
            plain.size() >= 15 &&
            memcmp(plain.data(), "3.4", 3) == 0) {
            plain.erase(plain.begin(), plain.begin() + 15);
        }
        result.payload.assign(plain.begin(), plain.end());
        result.ok = true;
        return result;
    }

    if (prefix == PREFIX_6699) {
        if (version_ != ProtocolVersion::V35 || frame.size() < 18) {
            return result;
        }
        result.sequence = read_u32(frame.data() + 6);
        result.command = read_u32(frame.data() + 10);
        uint32_t length = read_u32(frame.data() + 14);
        if (length < 28 || length > MAX_FRAME_SIZE) {
            return result;
        }
        size_t message_end = 18 + length;
        if (frame.size() < message_end + 4) {
            return result;
        }

        const uint8_t *iv = frame.data() + 18;
        size_t cipher_length = length - 28;
        const uint8_t *cipher = iv + 12;
        const uint8_t *tag = cipher + cipher_length;

        std::vector<uint8_t> plain(cipher_length);
        mbedtls_gcm_context ctx;
        mbedtls_gcm_init(&ctx);
        int gcm_result = mbedtls_gcm_setkey(
            &ctx, MBEDTLS_CIPHER_ID_AES, key_, 128);
        if (gcm_result == 0) {
            gcm_result = mbedtls_gcm_auth_decrypt(
                &ctx, cipher_length, iv, 12,
                frame.data() + 4, 14,
                tag, 16, cipher, plain.data());
        }
        mbedtls_gcm_free(&ctx);
        if (gcm_result != 0) {
            return result;
        }

        if (plain.size() < 4) {
            return result;
        }
        result.retcode = read_u32(plain.data());
        plain.erase(plain.begin(), plain.begin() + 4);
        if (plain.size() >= 15 && memcmp(plain.data(), "3.5", 3) == 0) {
            plain.erase(plain.begin(), plain.begin() + 15);
        }
        result.payload.assign(plain.begin(), plain.end());
        result.ok = true;
    }

    return result;
}

bool Codec::start_session(uint32_t sequence,
                          std::vector<uint8_t> &frame)
{
    if (version_ == ProtocolVersion::V33) {
        return false;
    }
    esp_fill_random(local_nonce_, sizeof(local_nonce_));
    have_local_nonce_ = true;
    have_remote_nonce_ = false;
    memcpy(key_, real_key_, 16);

    std::string nonce(reinterpret_cast<const char *>(local_nonce_), 16);
    frame = encode(CMD_SESS_KEY_NEG_START, nonce, sequence);
    return !frame.empty();
}

bool Codec::finish_session(const std::string &response_payload,
                           uint32_t sequence,
                           std::vector<uint8_t> &frame)
{
    if (response_payload.size() < 48 ||
        !have_local_nonce_ ||
        version_ == ProtocolVersion::V33) {
        return false;
    }

    const uint8_t *payload = reinterpret_cast<const uint8_t *>(
        response_payload.data());
    memcpy(remote_nonce_, payload, 16);

    uint8_t expected[32];
    hmac_sha256(real_key_, 16, local_nonce_, 16, expected);
    if (!constant_time_equal(expected, payload + 16, 32)) {
        return false;
    }
    uint8_t finish[32];
    hmac_sha256(real_key_, 16, remote_nonce_, 16, finish);
    std::string finish_payload(reinterpret_cast<const char *>(finish), 32);
    frame = encode(CMD_SESS_KEY_NEG_FINISH, finish_payload, sequence);
    if (frame.empty()) {
        return false;
    }

    uint8_t xor_nonce[16];
    for (uint16_t i = 0; i < 16; ++i) {
        xor_nonce[i] = local_nonce_[i] ^ remote_nonce_[i];
    }

    if (version_ == ProtocolVersion::V34) {
        mbedtls_aes_context ctx;
        mbedtls_aes_init(&ctx);
        int result = mbedtls_aes_setkey_enc(&ctx, real_key_, 128);
        if (result == 0) {
            result = mbedtls_aes_crypt_ecb(
                &ctx, MBEDTLS_AES_ENCRYPT, xor_nonce, key_);
        }
        mbedtls_aes_free(&ctx);
        have_remote_nonce_ = result == 0;
        return result == 0;
    }

    uint8_t iv[12];
    memcpy(iv, local_nonce_, 12);
    std::vector<uint8_t> cipher(16);
    uint8_t tag[16];
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    int result = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES,
                                    real_key_, 128);
    if (result == 0) {
        result = mbedtls_gcm_crypt_and_tag(
            &ctx, MBEDTLS_GCM_ENCRYPT, 16, iv, 12,
            nullptr, 0, xor_nonce, cipher.data(), 16, tag);
    }
    mbedtls_gcm_free(&ctx);
    if (result == 0) {
        memcpy(key_, cipher.data(), 16);
    }
    if (result != 0) {
        return false;
    }

    have_remote_nonce_ = true;
    return true;
}

bool Codec::is_session_ready() const
{
    return version_ == ProtocolVersion::V33 ||
           (have_local_nonce_ && have_remote_nonce_);
}

void Codec::reset_session()
{
    have_local_nonce_ = false;
    have_remote_nonce_ = false;
    memcpy(key_, real_key_, 16);
}

bool extract_frame(const uint8_t *buffer, size_t size, size_t &consumed,
                   std::vector<uint8_t> &frame)
{
    size_t offset = 0;
    while (size - offset >= 4) {
        const uint8_t *data = buffer + offset;
        const size_t remaining = size - offset;
        uint32_t prefix = read_u32(data);
        size_t total = 0;

        if (prefix == PREFIX_55AA) {
            if (remaining < 16) {
                break;
            }
            uint32_t length = read_u32(data + 12);
            if (length > MAX_FRAME_SIZE) {
                ++offset;
                continue;
            }
            total = 16 + length;
        } else if (prefix == PREFIX_6699) {
            if (remaining < 18) {
                break;
            }
            uint32_t length = read_u32(data + 14);
            if (length > MAX_FRAME_SIZE) {
                ++offset;
                continue;
            }
            total = 18 + length + 4;
        } else {
            ++offset;
            continue;
        }

        if (remaining < total) {
            break;
        }

        frame.assign(data, data + total);
        consumed = offset + total;
        return true;
    }
    consumed = offset;
    return false;
}

bool extract_frame(std::vector<uint8_t> &buffer,
                   std::vector<uint8_t> &frame)
{
    size_t offset = 0;
    const bool found = extract_frame(buffer.data(), buffer.size(), offset, frame);
    if (offset != 0) buffer.erase(buffer.begin(), buffer.begin() + offset);
    return found;
}

} // namespace tuya
