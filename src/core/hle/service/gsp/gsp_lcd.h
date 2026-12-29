// Copyright 2015 Citra Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.
// Modified by the Claudhar Project in 2026; changes are marked "Claudhar:".

#pragma once

#include "core/hle/service/service.h"

namespace Service::GSP {

class GSP_LCD final : public ServiceFramework<GSP_LCD> {
public:
    GSP_LCD();
    ~GSP_LCD() = default;

    std::string_view GetRunAheadFamily(std::string_view) const override {
        return "gsp::Lcd";
    }

private:
    // Claudhar: the brightness of a screen, as a level from 1 to 5. The HOME Menu's goes to the
    // frontend, which sets the device's. Emulation thread.
    void SetBrightness(Kernel::HLERequestContext& ctx);

    // Claudhar: the same as a raw value, which is only logged, as an automatic dimming may use it.
    // Emulation thread.
    void SetBrightnessRaw(Kernel::HLERequestContext& ctx);

    SERVICE_SERIALIZATION_SIMPLE
};

} // namespace Service::GSP

BOOST_CLASS_EXPORT_KEY(Service::GSP::GSP_LCD)
