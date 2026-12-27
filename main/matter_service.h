#pragma once

#include <cstdint>
#include <lib/core/CHIPError.h>
#include <setup_payload/QRCodeSetupPayloadGenerator.h>

namespace bridge::matter {

struct Status {
    unsigned fabric_count;
    bool window_open;
    bool commissioning_active;
};

struct OnboardingCodes {
    char qr[chip::QRCodeBasicSetupPayloadGenerator::kMaxQRCodeBase38RepresentationLength + 1]{};
    char manual[64]{};
    CHIP_ERROR qr_error = CHIP_NO_ERROR;
    CHIP_ERROR manual_error = CHIP_NO_ERROR;
};

enum class WindowAction : intptr_t { open, close, open_if_uncommissioned };

Status get_status();
OnboardingCodes get_onboarding_codes();
CHIP_ERROR request_window(WindowAction action);

} // namespace bridge::matter
