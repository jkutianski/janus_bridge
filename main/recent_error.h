#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace bridge {

class RecentError {
public:
    static constexpr int64_t window_us = 15LL * 60 * 1000000;
    using Message = std::array<char, 512>;

    struct Snapshot {
        Message device_error;
        size_t device_error_count;
        std::array<char, 48> oled_error{};
    };

    void record(const char *device_id, uint16_t device_index, const char *text, int64_t now_us)
    {
        const Message message = normalize(text);
        if (!message[0]) return;
        expire(now_us);
        const auto existing = std::find_if(errors_.begin(), errors_.end(), [&](const Entry &entry) {
            return entry.device_id == device_id && entry.message == message.data();
        });
        if (existing == errors_.end()) {
            errors_.push_back({device_id, message.data(), now_us});
        } else {
            if (now_us < existing->timestamp_us) return;
            existing->timestamp_us = now_us;
        }
        if (!message_[0] || now_us >= device_timestamp_us_) {
            char prefix[24]{};
            std::snprintf(prefix, sizeof(prefix), "Device %u: ", device_index);
            const size_t prefix_length = std::strlen(prefix);
            const size_t length = std::min(std::strlen(message.data()),
                                          message_.size() - prefix_length - 1);
            message_.fill(0);
            std::memcpy(message_.data(), prefix, prefix_length);
            std::memcpy(message_.data() + prefix_length, message.data(), length);
            device_timestamp_us_ = now_us;
        }
    }

    Snapshot current(int64_t now_us)
    {
        expire(now_us);
        const bool device_recent = message_[0] && recent(device_timestamp_us_, now_us);
        Snapshot snapshot{device_recent ? message_ : Message{'n', 'o', 'n', 'e', '\0'},
                          static_cast<size_t>(std::count_if(errors_.begin(), errors_.end(),
                              [&](const Entry &entry) { return recent(entry.timestamp_us, now_us); }))};
        std::snprintf(snapshot.oled_error.data(), snapshot.oled_error.size(),
                      "Dev errors 15m: %zu", snapshot.device_error_count);
        return snapshot;
    }

private:
    struct Entry {
        std::string device_id;
        std::string message;
        int64_t timestamp_us;
    };

    void expire(int64_t now_us)
    {
        errors_.erase(std::remove_if(errors_.begin(), errors_.end(), [&](const Entry &entry) {
            return now_us >= entry.timestamp_us && now_us - entry.timestamp_us >= window_us;
        }), errors_.end());
    }

    static bool recent(int64_t timestamp_us, int64_t now_us)
    {
        return now_us >= timestamp_us && now_us - timestamp_us < window_us;
    }

    static Message normalize(const char *text)
    {
        Message result{};
        if (!text) return result;
        size_t length = 0;
        while (*text && length < result.size() - 1) {
            if (*text == '\x1b' && text[1] == '[') {
                text += 2;
                while (*text && !(*text >= '@' && *text <= '~')) ++text;
                if (*text) ++text;
                continue;
            }
            const char ch = *text++;
            if (ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ') {
                if (length && result[length - 1] != ' ') result[length++] = ' ';
            } else if (static_cast<unsigned char>(ch) >= ' ') {
                result[length++] = ch;
            }
        }
        while (length && result[length - 1] == ' ') result[--length] = '\0';
        return result;
    }

    Message message_{};
    std::vector<Entry> errors_;
    int64_t device_timestamp_us_ = 0;
};

void record_error(const char *device_id, uint16_t device_index, const char *message);
RecentError::Snapshot recent_error();

} // namespace bridge
