// SPDX-License-Identifier: Apache-2.0
#include <aidl/android/hardware/memtrack/BnMemtrack.h>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

#include "service.h"

using namespace aidl::android::hardware::memtrack;
using ndk::ScopedAStatus;

namespace {
class Memtrack final : public BnMemtrack {
    ScopedAStatus getGpuDeviceInfo(std::vector<DeviceInfo>* out) override {
        DeviceInfo gpu;
        gpu.id = 0;
        gpu.name = "PowerVR Rogue GE8320";
        *out = {gpu};
        return ScopedAStatus::ok();
    }

    ScopedAStatus getMemory(int32_t pid, MemtrackType type,
                            std::vector<MemtrackRecord>* out) override {
        out->clear();
        if (pid < 0) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        switch (type) {
            case MemtrackType::GL: break;
            case MemtrackType::GRAPHICS:
            case MemtrackType::CAMERA:
            case MemtrackType::MULTIMEDIA:
            case MemtrackType::OTHER: return ScopedAStatus::ok();
            default: return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        }

        // Rogue process stats: tag, PID, private bytes.
        // Shared ION buffers must not be counted again as private GL memory.
        std::ifstream stats("/proc/pvr/memtrack_stats");
        if (!stats) return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        int64_t total = 0;
        std::string line;
        while (std::getline(stats, line)) {
            std::string tag;
            int owner;
            int64_t bytes;
            std::istringstream row(line);
            if (!(row >> tag >> owner >> bytes) || owner <= 0 || bytes < 0) continue;
            if (pid != 0 && owner != pid) continue;
            if (bytes > std::numeric_limits<int64_t>::max() - total)
                return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
            total += bytes;
        }
        MemtrackRecord record;
        record.flags = MemtrackRecord::FLAG_SMAPS_UNACCOUNTED | MemtrackRecord::FLAG_PRIVATE |
                       MemtrackRecord::FLAG_SYSTEM | MemtrackRecord::FLAG_NONSECURE;
        record.sizeInBytes = total;
        out->push_back(record);
        return ScopedAStatus::ok();
    }
};
}  // namespace

int main() {
    return runService<Memtrack>();
}
