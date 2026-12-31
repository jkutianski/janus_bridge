#pragma once

#include <stdint.h>
#include <stddef.h>
#include <vector>
#include <string>

namespace tuya {

enum class ProtocolVersion : uint8_t {
    V33 = 33,
    V34 = 34,
    V35 = 35,
};

enum Command : uint32_t {
    CMD_DP_QUERY = 0x0a,
    CMD_DP_UPDATE = 0x06,
    CMD_CONTROL = 0x07,
    CMD_STATUS = 0x08,
    CMD_HEART_BEAT = 0x09,
    CMD_CONTROL_NEW = 0x0d,
    CMD_DP_QUERY_NEW = 0x10,
    CMD_SESS_KEY_NEG_START = 0x03,
    CMD_SESS_KEY_NEG_RESP = 0x04,
    CMD_SESS_KEY_NEG_FINISH = 0x05,
};

struct DecodedFrame {
    bool ok = false;
    uint32_t sequence = 0;
    uint32_t command = 0;
    uint32_t retcode = 0;
    std::string payload;
};

class Codec {
public:
    Codec(ProtocolVersion version, const uint8_t (&local_key)[16]);
    ~Codec();

    std::vector<uint8_t> encode(uint32_t command,
                                const std::string &payload,
                                uint32_t sequence);
    DecodedFrame decode(const std::vector<uint8_t> &frame);

    bool start_session(uint32_t sequence,
                       std::vector<uint8_t> &frame);
    bool finish_session(const std::string &response_payload,
                        uint32_t sequence,
                        std::vector<uint8_t> &frame);
    bool is_session_ready() const;
    void reset_session();

private:
    ProtocolVersion version_;
    uint8_t real_key_[16] {};
    uint8_t key_[16] {};
    uint8_t local_nonce_[16] {};
    uint8_t remote_nonce_[16] {};
    bool have_local_nonce_ = false;
    bool have_remote_nonce_ = false;

    std::vector<uint8_t> encode55(uint32_t sequence,
                                  uint32_t command,
                                  const std::string &payload,
                                  bool use_hmac);
    std::vector<uint8_t> encode35(uint32_t sequence,
                                  uint32_t command,
                                  const std::string &payload);
};

bool extract_frame(std::vector<uint8_t> &buffer,
                   std::vector<uint8_t> &frame);

bool extract_frame(const uint8_t *buffer, size_t size, size_t &consumed,
                   std::vector<uint8_t> &frame);

} // namespace tuya
