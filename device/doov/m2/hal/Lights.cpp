// SPDX-License-Identifier: Apache-2.0
#include <aidl/android/hardware/light/BnLights.h>
#include <atomic>
#include <android-base/file.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>

#include "service.h"

using namespace aidl::android::hardware::light;
using ndk::ScopedAStatus;

namespace {
constexpr char kLed[] = "/sys/class/leds/lcd-backlight/";

int maxBrightness() {
    // A late LED probe must not make the fallback permanent.
    static std::atomic<int> cached{0};
    const int known = cached.load();
    if (known > 0) return known;
    std::string raw;
    int value;
    if (android::base::ReadFileToString(std::string(kLed) + "max_brightness", &raw) &&
        android::base::ParseInt(android::base::Trim(raw), &value, 1, 65535)) {
        cached.store(value);
        return value;
    }
    return 255;
}

class Lights final : public BnLights {
    ScopedAStatus getLights(std::vector<HwLight>* out) override {
        HwLight panel;
        panel.id = 0;
        panel.ordinal = 1;
        panel.type = LightType::BACKLIGHT;
        *out = {panel};
        return ScopedAStatus::ok();
    }

    ScopedAStatus setLightState(int32_t id, const HwLightState& state) override {
        if (id != 0) return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        const uint32_t rgb = state.color;
        const int y = (77 * ((rgb >> 16) & 255) + 150 * ((rgb >> 8) & 255) +
                       29 * (rgb & 255)) >> 8;
        const int maximum = maxBrightness();
        const int level = (y * maximum + 127) / 255;
        if (!android::base::WriteStringToFile(std::to_string(level), std::string(kLed) + "brightness"))
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        return ScopedAStatus::ok();
    }
};
}  // namespace

int main() {
    return runService<Lights>();
}
