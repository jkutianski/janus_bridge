#ifdef NDEBUG
#undef NDEBUG
#endif

#include "tuya_protocol.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <mbedtls/aes.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>

void esp_fill_random(void *buffer, size_t length)
{
    auto *bytes = static_cast<uint8_t *>(buffer);
    for (size_t i = 0; i < length; ++i) {
        bytes[i] = static_cast<uint8_t>(i + 1);
    }
}

static void append_u32(std::vector<uint8_t> &out, uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<uint8_t>(value >> shift));
    }
}

static uint32_t read_u32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

static std::vector<uint8_t> response35(const uint8_t key[16], uint32_t command,
                                       uint32_t retcode,
                                       const std::vector<uint8_t> &payload)
{
    std::vector<uint8_t> plain;
    append_u32(plain, retcode);
    plain.insert(plain.end(), payload.begin(), payload.end());
    std::vector<uint8_t> frame;
    append_u32(frame, 0x6699);
    frame.insert(frame.end(), 2, 0);
    append_u32(frame, 1);
    append_u32(frame, command);
    append_u32(frame, static_cast<uint32_t>(plain.size() + 28));
    uint8_t iv[12] = {};
    std::vector<uint8_t> cipher(plain.size());
    uint8_t tag[16];
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    assert(mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) == 0);
    assert(mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, plain.size(),
                                     iv, sizeof(iv), frame.data() + 4, 14,
                                     plain.data(), cipher.data(), sizeof(tag), tag) == 0);
    mbedtls_gcm_free(&ctx);
    frame.insert(frame.end(), iv, iv + sizeof(iv));
    frame.insert(frame.end(), cipher.begin(), cipher.end());
    frame.insert(frame.end(), tag, tag + sizeof(tag));
    append_u32(frame, 0x9966);
    return frame;
}

static std::vector<uint8_t> decrypt35(const std::vector<uint8_t> &frame,
                                      const uint8_t key[16])
{
    assert(frame.size() >= 50);
    const size_t length = read_u32(frame.data() + 14) - 28;
    assert(frame.size() == length + 50);
    std::vector<uint8_t> plain(length);
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    assert(mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) == 0);
    assert(mbedtls_gcm_auth_decrypt(&ctx, length, frame.data() + 18, 12,
                                    frame.data() + 4, 14,
                                    frame.data() + 30 + length, 16,
                                    frame.data() + 30, plain.data()) == 0);
    mbedtls_gcm_free(&ctx);
    return plain;
}

static void test_session35()
{
    const uint8_t key[16] = {'0','1','2','3','4','5','6','7',
                             '8','9','a','b','c','d','e','f'};
    tuya::Codec codec(tuya::ProtocolVersion::V35, key);
    std::vector<uint8_t> start;
    assert(codec.start_session(1, start));
    assert(read_u32(start.data() + 10) == 3);
    const std::vector<uint8_t> local = decrypt35(start, key);
    assert(local.size() == 16);

    std::vector<uint8_t> response(48);
    for (size_t i = 0; i < 16; ++i) {
        response[i] = static_cast<uint8_t>(0x40 + i);
    }
    assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           key, 16, local.data(), local.size(),
                           response.data() + 16) == 0);
    tuya::DecodedFrame decoded = codec.decode(
        response35(key, 4, 0, response));
    assert(decoded.ok && decoded.retcode == 0 && decoded.command == 4);
    assert(decoded.payload == std::string(response.begin(), response.end()));

    std::vector<uint8_t> finish;
    assert(codec.finish_session(decoded.payload, 2, finish));
    assert(codec.is_session_ready());
    assert(read_u32(finish.data() + 10) == 5);
    std::vector<uint8_t> finish_plain = decrypt35(finish, key);
    uint8_t expected[32];
    assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           key, 16, response.data(), 16, expected) == 0);
    assert(finish_plain == std::vector<uint8_t>(expected, expected + 32));

    uint8_t mixed[16];
    for (size_t i = 0; i < 16; ++i) {
        mixed[i] = local[i] ^ response[i];
    }
    uint8_t session_key[16];
    uint8_t tag[16];
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    assert(mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) == 0);
    assert(mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, 16,
                                     local.data(), 12, nullptr, 0,
                                     mixed, session_key, sizeof(tag), tag) == 0);
    mbedtls_gcm_free(&ctx);

    auto query = codec.encode(tuya::CMD_DP_QUERY_NEW, "{}", 3);
    assert(read_u32(query.data() + 10) == 0x10);
    assert(decrypt35(query, session_key) == std::vector<uint8_t>({'{', '}'}));
    auto control = codec.encode(tuya::CMD_CONTROL_NEW, "{}", 4);
    assert(read_u32(control.data() + 10) == 0x0d);
    auto plain = decrypt35(control, session_key);
    assert(plain.size() == 17 && memcmp(plain.data(), "3.5", 3) == 0);
    assert(plain[15] == '{' && plain[16] == '}');

    decoded = codec.decode(response35(session_key, 0x10, 7, {}));
    assert(decoded.ok && decoded.retcode == 7 && decoded.payload.empty());

}

static void test_invalid_session35()
{
    const uint8_t key[16] = {};
    tuya::Codec codec(tuya::ProtocolVersion::V35, key);
    std::vector<uint8_t> start;
    assert(codec.start_session(1, start));
    std::vector<uint8_t> finish;
    assert(!codec.finish_session(std::string(48, '\0'), 2, finish));
    assert(!codec.is_session_ready());
}

static void test_session34()
{
    const uint8_t key[16] = {'0','1','2','3','4','5','6','7',
                             '8','9','a','b','c','d','e','f'};
    tuya::Codec codec(tuya::ProtocolVersion::V34, key);
    std::vector<uint8_t> start;
    assert(codec.start_session(1, start));
    uint8_t local[16];
    std::vector<uint8_t> response(64, 16);
    for (size_t i = 0; i < 16; ++i) {
        local[i] = static_cast<uint8_t>(i + 1);
        response[i] = static_cast<uint8_t>(0x40 + i);
    }
    assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           key, 16, local, 16, response.data() + 16) == 0);

    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    assert(mbedtls_aes_setkey_enc(&aes, key, 128) == 0);
    std::vector<uint8_t> encrypted(response.size());
    for (size_t i = 0; i < response.size(); i += 16) {
        assert(mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT,
                                     response.data() + i, encrypted.data() + i) == 0);
    }
    std::vector<uint8_t> frame;
    append_u32(frame, 0x55aa);
    append_u32(frame, 1);
    append_u32(frame, 4);
    append_u32(frame, static_cast<uint32_t>(4 + encrypted.size() + 36));
    append_u32(frame, 0);
    frame.insert(frame.end(), encrypted.begin(), encrypted.end());
    uint8_t mac[32];
    assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           key, 16, frame.data(), frame.size(), mac) == 0);
    frame.insert(frame.end(), mac, mac + 32);
    append_u32(frame, 0xaa55);

    auto decoded = codec.decode(frame);
    assert(decoded.ok && decoded.retcode == 0 && decoded.command == 4);
    assert(decoded.payload == std::string(response.begin(), response.begin() + 48));
    std::vector<uint8_t> finish;
    assert(codec.finish_session(decoded.payload, 2, finish));
    assert(codec.is_session_ready());

    uint8_t mixed[16];
    uint8_t session_key[16];
    for (size_t i = 0; i < 16; ++i) {
        mixed[i] = local[i] ^ response[i];
    }
    assert(mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, mixed, session_key) == 0);
    mbedtls_aes_free(&aes);
    auto query = codec.encode(tuya::CMD_DP_QUERY_NEW, "{}", 3);
    assert(read_u32(query.data() + 8) == 0x10);
    assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           session_key, 16, query.data(), query.size() - 36, mac) == 0);
    assert(memcmp(mac, query.data() + query.size() - 36, 32) == 0);
    mbedtls_aes_init(&aes);
    assert(mbedtls_aes_setkey_dec(&aes, session_key, 128) == 0);
    uint8_t plain[16];
    assert(mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT,
                                 query.data() + 16, plain) == 0);
    mbedtls_aes_free(&aes);
    assert(plain[0] == '{' && plain[1] == '}' && plain[2] == 14);

    const auto control = codec.encode(tuya::CMD_CONTROL, "{}", 4);
    assert(read_u32(control.data() + 12) + 16 == control.size());
    assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           session_key, 16, control.data(), control.size() - 36, mac) == 0);
    assert(memcmp(mac, control.data() + control.size() - 36, 32) == 0);
    mbedtls_aes_init(&aes);
    assert(mbedtls_aes_setkey_dec(&aes, session_key, 128) == 0);
    uint8_t control_plain[32];
    for (size_t i = 0; i < sizeof(control_plain); i += 16) {
        assert(mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT,
                                   control.data() + 16 + i, control_plain + i) == 0);
    }
    mbedtls_aes_free(&aes);
    assert(memcmp(control_plain, "3.4", 3) == 0);
    for (size_t i = 3; i < 15; ++i) assert(control_plain[i] == 0);
    assert(control_plain[15] == '{' && control_plain[16] == '}');
    for (size_t i = 17; i < sizeof(control_plain); ++i) assert(control_plain[i] == 15);

}

static void test_encode33()
{
    const uint8_t key[16] = {};
    tuya::Codec codec(tuya::ProtocolVersion::V33, key);
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    assert(mbedtls_aes_setkey_dec(&aes, key, 128) == 0);
    for (uint32_t command : {tuya::CMD_DP_QUERY, tuya::CMD_CONTROL}) {
        const auto frame = codec.encode(command, "{}", 7);
        const bool has_header = command == tuya::CMD_CONTROL;
        const size_t payload_offset = has_header ? 31 : 16;
        assert(read_u32(frame.data()) == 0x55aa);
        assert(read_u32(frame.data() + 4) == 7);
        assert(read_u32(frame.data() + 8) == command);
        assert(read_u32(frame.data() + 12) + 16 == frame.size());
        if (has_header) {
            assert(memcmp(frame.data() + 16, "3.3", 3) == 0);
            for (size_t i = 19; i < 31; ++i) assert(frame[i] == 0);
        }
        uint8_t plain[16];
        assert(mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT,
                                   frame.data() + payload_offset, plain) == 0);
        assert(plain[0] == '{' && plain[1] == '}');
        for (size_t i = 2; i < 16; ++i) assert(plain[i] == 14);
        assert(read_u32(frame.data() + frame.size() - 4) == 0xaa55);
    }
    mbedtls_aes_free(&aes);
}

static void test_frame_resynchronization()
{
    const uint8_t key[16] = {};
    for (auto version : {tuya::ProtocolVersion::V33, tuya::ProtocolVersion::V35}) {
        tuya::Codec codec(version, key);
        const auto first = codec.encode(tuya::CMD_DP_QUERY, "{}", 1);
        const auto second = codec.encode(tuya::CMD_DP_QUERY, "{}", 2);
        std::vector<uint8_t> buffer(4096, 0x7f);
        append_u32(buffer, version == tuya::ProtocolVersion::V33 ? 0x55aa : 0x6699);
        buffer.insert(buffer.end(), version == tuya::ProtocolVersion::V33 ? 8 : 10, 0);
        append_u32(buffer, 0xffffffff);
        buffer.insert(buffer.end(), first.begin(), first.end());
        buffer.insert(buffer.end(), second.begin(), second.begin() + 3);
        std::vector<uint8_t> frame;
        assert(tuya::extract_frame(buffer, frame));
        assert(frame == first);
        assert(buffer == std::vector<uint8_t>(second.begin(), second.begin() + 3));
        assert(!tuya::extract_frame(buffer, frame));
        assert(frame == first);
        buffer.insert(buffer.end(), second.begin() + 3, second.end() - 1);
        assert(!tuya::extract_frame(buffer, frame));
        assert(buffer.size() == second.size() - 1);
        buffer.push_back(second.back());
        assert(tuya::extract_frame(buffer, frame));
        assert(frame == second && buffer.empty());

        buffer.assign(20, 0x7f);
        buffer.insert(buffer.end(), first.begin(), first.begin() + 6);
        assert(!tuya::extract_frame(buffer, frame));
        assert(buffer == std::vector<uint8_t>(first.begin(), first.begin() + 6));
        assert(frame == second);
        buffer.insert(buffer.end(), first.begin() + 6, first.end());
        assert(tuya::extract_frame(buffer, frame));
        assert(frame == first && buffer.empty());

        std::vector<uint8_t> batch(5, 0x7f);
        batch.insert(batch.end(), first.begin(), first.end());
        batch.insert(batch.end(), 2, 0x7f);
        batch.insert(batch.end(), second.begin(), second.end());
        batch.insert(batch.end(), 3, 0x7f);
        batch.insert(batch.end(), first.begin(), first.begin() + 6);
        const auto original = batch;
        size_t offset = 0;
        size_t consumed = 99;
        assert(tuya::extract_frame(batch.data(), batch.size(), consumed, frame));
        assert(frame == first && consumed == 5 + first.size());
        offset += consumed;
        assert(tuya::extract_frame(batch.data() + offset, batch.size() - offset, consumed, frame));
        assert(frame == second && consumed == 2 + second.size());
        offset += consumed;
        assert(!tuya::extract_frame(batch.data() + offset, batch.size() - offset, consumed, frame));
        assert(frame == second && consumed == 3);
        offset += consumed;
        assert(batch == original);
        assert(std::vector<uint8_t>(batch.begin() + offset, batch.end()) ==
               std::vector<uint8_t>(first.begin(), first.begin() + 6));
    }
    std::vector<uint8_t> noise(100, 0x7f);
    std::vector<uint8_t> frame;
    assert(!tuya::extract_frame(noise, frame));
    assert(noise == std::vector<uint8_t>(3, 0x7f));
}

int main()
{
    test_session35();
    test_invalid_session35();
    test_session34();
    test_encode33();
    test_frame_resynchronization();
    return 0;
}
