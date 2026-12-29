// Copyright 2015 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#include "claudhar/home_menu/home_menu_session.h"
#include "common/archives.h"
#include "common/logging/log.h"
#include "core/hle/ipc_helpers.h"
#include "core/hle/service/gsp/gsp_lcd.h"

SERIALIZE_EXPORT_IMPL(Service::GSP::GSP_LCD)

namespace Service::GSP {

GSP_LCD::GSP_LCD() : ServiceFramework("gsp::Lcd") {
    static const FunctionInfo functions[] = {
        // clang-format off
        {0x000A, &GSP_LCD::SetBrightnessRaw, "SetBrightnessRaw"},
        {0x000B, &GSP_LCD::SetBrightness, "SetBrightness"},
        {0x000F, nullptr, "PowerOnAllBacklights"},
        {0x0010, nullptr, "PowerOffAllBacklights"},
        {0x0011, nullptr, "PowerOnBacklight"},
        {0x0012, nullptr, "PowerOffBacklight"},
        {0x0013, nullptr, "SetLedForceOff"},
        {0x0014, nullptr, "GetVendor"},
        {0x0015, nullptr, "GetBrightness"},
        // clang-format on
    };
    RegisterHandlers(functions);
};

// Claudhar: see the header; without a frontend's interest it answers as the stub did
void GSP_LCD::SetBrightness(Kernel::HLERequestContext& ctx) {
    IPC::RequestParser rp(ctx);
    const u32 screens = rp.Pop<u32>();
    const u32 level = rp.Pop<u32>();
    LOG_DEBUG(Service_GSP, "screens={}, level={}", screens, level);
    Claudhar::HomeMenu::GetSession().SetBrightness(level);

    IPC::RequestBuilder rb = rp.MakeBuilder(1, 0);
    rb.Push(ResultSuccess);
}

// Claudhar: see the header
void GSP_LCD::SetBrightnessRaw(Kernel::HLERequestContext& ctx) {
    IPC::RequestParser rp(ctx);
    const u32 screens = rp.Pop<u32>();
    const u32 value = rp.Pop<u32>();
    LOG_INFO(Service_GSP, "(STUBBED) screens={}, value={:#x}", screens, value);

    IPC::RequestBuilder rb = rp.MakeBuilder(1, 0);
    rb.Push(ResultSuccess);
}

} // namespace Service::GSP
