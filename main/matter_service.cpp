#include "matter_service.h"

#include <esp_log.h>
#include <app/server/Server.h>
#include <platform/PlatformManager.h>
#include <setup_payload/OnboardingCodesUtil.h>

namespace bridge::matter {
namespace {

constexpr char kTag[] = "bridge-matter";

void apply_window_action(intptr_t value)
{
    const auto action = static_cast<WindowAction>(value);
    chip::Server &server = chip::Server::GetInstance();
    chip::CommissioningWindowManager &manager = server.GetCommissioningWindowManager();
    if (action == WindowAction::open_if_uncommissioned) {
        if (server.GetFabricTable().FabricCount() != 0) {
            ESP_LOGI(kTag, "BOOT pairing ignored: bridge is commissioned");
            return;
        }
        if (manager.IsCommissioningWindowOpen()) {
            ESP_LOGI(kTag, "BOOT pairing: commissioning window is already open");
            return;
        }
    }
    if (action == WindowAction::close) {
        manager.CloseCommissioningWindow();
        return;
    }
    CHIP_ERROR err = manager.OpenBasicCommissioningWindow(
        chip::System::Clock::Seconds16(900),
        chip::CommissioningWindowAdvertisement::kAllSupported);
    if (err != CHIP_NO_ERROR) {
        ESP_LOGE(kTag, "Failed to open commissioning window: %" CHIP_ERROR_FORMAT, err.Format());
    } else {
        ESP_LOGI(kTag, "Commissioning window opened for 15 minutes");
    }
}

} // namespace

Status get_status()
{
    chip::DeviceLayer::StackLock lock;
    chip::Server &server = chip::Server::GetInstance();
    return {server.GetFabricTable().FabricCount(),
            server.GetCommissioningWindowManager().IsCommissioningWindowOpen(),
            server.GetFailSafeContext().IsFailSafeArmed()};
}

OnboardingCodes get_onboarding_codes()
{
    chip::DeviceLayer::StackLock lock;
    OnboardingCodes codes;
    chip::MutableCharSpan qr_span(codes.qr);
    chip::MutableCharSpan manual_span(codes.manual);
    const chip::RendezvousInformationFlags rendezvous = chip::RendezvousInformationFlag::kBLE;
    codes.qr_error = GetQRCode(qr_span, rendezvous);
    codes.manual_error = GetManualPairingCode(manual_span, rendezvous);
    if (codes.qr_error != CHIP_NO_ERROR) {
        ESP_LOGE(kTag, "Failed to generate QR payload: %" CHIP_ERROR_FORMAT, codes.qr_error.Format());
    }
    if (codes.manual_error != CHIP_NO_ERROR) {
        ESP_LOGE(kTag, "Failed to generate manual code: %" CHIP_ERROR_FORMAT, codes.manual_error.Format());
    }
    return codes;
}

CHIP_ERROR request_window(WindowAction action)
{
    CHIP_ERROR err = chip::DeviceLayer::PlatformMgr().ScheduleWork(
        apply_window_action, static_cast<intptr_t>(action));
    if (err != CHIP_NO_ERROR) {
        ESP_LOGE(kTag, "Failed to schedule commissioning action: %" CHIP_ERROR_FORMAT, err.Format());
    }
    return err;
}

} // namespace bridge::matter
