// SPDX-License-Identifier: Apache-2.0
// Lightweight OSS Sensors 2.0 MultiHAL SubHAL for DOOV M2 physical accelerometer.

#define LOG_TAG "SensorsSubHalM2"

#include <SubHal.h>

#include <android/hardware/sensors/1.0/types.h>
#include <errno.h>
#include <fcntl.h>
#include <log/log.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using ::android::sp;
using ::android::hardware::hidl_handle;
using ::android::hardware::hidl_string;
using ::android::hardware::hidl_vec;
using ::android::hardware::Return;
using ::android::hardware::Void;
using ::android::hardware::sensors::V1_0::Event;
using ::android::hardware::sensors::V1_0::MetaDataEventType;
using ::android::hardware::sensors::V1_0::OperationMode;
using ::android::hardware::sensors::V1_0::RateLevel;
using ::android::hardware::sensors::V1_0::Result;
using ::android::hardware::sensors::V1_0::SensorFlagBits;
using ::android::hardware::sensors::V1_0::SensorInfo;
using ::android::hardware::sensors::V1_0::SensorStatus;
using ::android::hardware::sensors::V1_0::SensorType;
using ::android::hardware::sensors::V1_0::SharedMemInfo;
using ::android::hardware::sensors::V2_0::implementation::IHalProxyCallback;
using ::android::hardware::sensors::V2_0::implementation::ISensorsSubHal;

constexpr int32_t kAccelHandle = 1;
constexpr int64_t kMinDelayNs = 5000000LL;    // 5 ms (200 Hz)
constexpr int64_t kMaxDelayNs = 200000000LL;  // 200 ms (5 Hz)
constexpr int8_t kDataAction = 0;
constexpr int8_t kFlushAction = 1;

constexpr const char* kAccDevPath = "/dev/m_acc_misc";
constexpr const char* kAccActivePath = "/sys/class/sensor/m_acc_misc/accactive";
constexpr const char* kAccBatchPath = "/sys/class/sensor/m_acc_misc/accbatch";
constexpr const char* kAccFlushPath = "/sys/class/sensor/m_acc_misc/accflush";

struct __attribute__((packed)) MtkSensorEvent {
    int64_t time_stamp;
    int8_t handle;
    int8_t flush_action;
    int8_t status;
    int8_t reserved;
    int32_t word[6];
};
static_assert(sizeof(MtkSensorEvent) == 36, "Unexpected MtkSensorEvent layout");

bool writeSysfs(const char* path, const std::string& value) {
    int fd = TEMP_FAILURE_RETRY(open(path, O_WRONLY | O_CLOEXEC));
    if (fd < 0) {
        ALOGE("Failed to open %s for write: %s", path, strerror(errno));
        return false;
    }
    ssize_t n = TEMP_FAILURE_RETRY(write(fd, value.data(), value.size()));
    int err = errno;
    close(fd);
    if (n < 0 || static_cast<size_t>(n) != value.size()) {
        ALOGE("Failed to write '%s' to %s: %s", value.c_str(), path, strerror(err));
        return false;
    }
    return true;
}

float readDivisor() {
    int fd = TEMP_FAILURE_RETRY(open(kAccActivePath, O_RDONLY | O_CLOEXEC));
    if (fd < 0) {
        return 1000.0f;
    }
    char buf[32] = {};
    ssize_t n = TEMP_FAILURE_RETRY(read(fd, buf, sizeof(buf) - 1));
    close(fd);
    if (n > 0) {
        int div = atoi(buf);
        if (div > 0) {
            return static_cast<float>(div);
        }
    }
    return 1000.0f;
}

class M2AccelSubHal : public ISensorsSubHal {
  public:
    M2AccelSubHal() {
        mAccelInfo.sensorHandle = kAccelHandle;
        mAccelInfo.name = "DOOV M2 Accelerometer";
        mAccelInfo.vendor = "MediaTek";
        mAccelInfo.version = 1;
        mAccelInfo.type = SensorType::ACCELEROMETER;
        mAccelInfo.typeAsString = "android.sensor.accelerometer";
        mAccelInfo.maxRange = 39.2266f;  // +/- 4g in m/s^2
        mAccelInfo.resolution = 0.001f;
        mAccelInfo.power = 0.2f;
        mAccelInfo.minDelay = static_cast<int32_t>(kMinDelayNs / 1000);
        mAccelInfo.fifoReservedEventCount = 0;
        mAccelInfo.fifoMaxEventCount = 0;
        mAccelInfo.requiredPermission = "";
        mAccelInfo.maxDelay = static_cast<int32_t>(kMaxDelayNs / 1000);
        mAccelInfo.flags = static_cast<uint32_t>(SensorFlagBits::CONTINUOUS_MODE);
    }

    ~M2AccelSubHal() override {
        stopPollThread();
    }

    Return<void> getSensorsList(getSensorsList_cb _hidl_cb) override {
        std::vector<SensorInfo> list = {mAccelInfo};
        _hidl_cb(list);
        return Void();
    }

    Return<Result> setOperationMode(OperationMode mode) override {
        return (mode == OperationMode::NORMAL) ? Result::OK : Result::INVALID_OPERATION;
    }

    Return<Result> activate(int32_t sensorHandle, bool enabled) override {
        if (sensorHandle != kAccelHandle) {
            return Result::BAD_VALUE;
        }
        std::lock_guard<std::mutex> lock(mLock);
        if (enabled) {
            applyBatchLocked();
        }
        if (!writeSysfs(kAccActivePath, enabled ? "1" : "0")) {
            return Result::INVALID_OPERATION;
        }
        mActive = enabled;
        return Result::OK;
    }

    Return<Result> batch(int32_t sensorHandle, int64_t samplingPeriodNs,
                         int64_t maxReportLatencyNs) override {
        if (sensorHandle != kAccelHandle || samplingPeriodNs <= 0 || maxReportLatencyNs < 0) {
            return Result::BAD_VALUE;
        }
        std::lock_guard<std::mutex> lock(mLock);
        mSamplingPeriodNs = std::clamp(samplingPeriodNs, kMinDelayNs, kMaxDelayNs);
        mMaxReportLatencyNs = maxReportLatencyNs;
        if (!applyBatchLocked()) {
            return Result::INVALID_OPERATION;
        }
        return Result::OK;
    }

    Return<Result> flush(int32_t sensorHandle) override {
        if (sensorHandle != kAccelHandle) {
            return Result::BAD_VALUE;
        }
        sp<IHalProxyCallback> cb;
        {
            std::lock_guard<std::mutex> lock(mLock);
            if (!mActive) {
                return Result::BAD_VALUE;
            }
            cb = mCallback;
        }
        if (!writeSysfs(kAccFlushPath, "1") && cb != nullptr) {
            Event ev{};
            ev.timestamp = 0;
            ev.sensorHandle = kAccelHandle;
            ev.sensorType = SensorType::META_DATA;
            ev.u.meta.what = MetaDataEventType::META_DATA_FLUSH_COMPLETE;
            cb->postEvents({ev}, cb->createScopedWakelock(false));
        }
        return Result::OK;
    }

    Return<Result> injectSensorData(const Event&) override {
        return Result::INVALID_OPERATION;
    }

    Return<void> registerDirectChannel(const SharedMemInfo&,
                                       registerDirectChannel_cb _hidl_cb) override {
        _hidl_cb(Result::INVALID_OPERATION, -1);
        return Void();
    }

    Return<Result> unregisterDirectChannel(int32_t) override {
        return Result::INVALID_OPERATION;
    }

    Return<void> configDirectReport(int32_t, int32_t, RateLevel,
                                    configDirectReport_cb _hidl_cb) override {
        _hidl_cb(Result::INVALID_OPERATION, 0);
        return Void();
    }

    Return<void> debug(const hidl_handle& fd, const hidl_vec<hidl_string>&) override {
        if (fd == nullptr || fd->numFds < 1) {
            return Void();
        }
        std::lock_guard<std::mutex> lock(mLock);
        std::ostringstream ss;
        ss << "M2AccelSubHal: active=" << (mActive ? "true" : "false")
           << " period_ns=" << mSamplingPeriodNs
           << " latency_ns=" << mMaxReportLatencyNs
           << " divisor=" << mDivisor
           << " acc_fd=" << mAccFd << "\n";
        std::string out = ss.str();
        TEMP_FAILURE_RETRY(write(fd->data[0], out.data(), out.size()));
        return Void();
    }

    const std::string getName() override {
        return "M2AccelSubHal";
    }

    Return<Result> initialize(const sp<IHalProxyCallback>& halProxyCallback) override {
        stopPollThread();
        std::lock_guard<std::mutex> lock(mLock);
        mCallback = halProxyCallback;
        mActive = false;
        writeSysfs(kAccActivePath, "0");
        mDivisor = readDivisor();

        mAccFd = TEMP_FAILURE_RETRY(open(kAccDevPath, O_RDONLY | O_NONBLOCK | O_CLOEXEC));
        if (mAccFd < 0) {
            ALOGE("Failed to open %s: %s", kAccDevPath, strerror(errno));
            return Result::INVALID_OPERATION;
        }
        mWakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (mWakeFd < 0) {
            ALOGE("Failed to create eventfd: %s", strerror(errno));
            close(mAccFd);
            mAccFd = -1;
            return Result::INVALID_OPERATION;
        }
        mStopThread.store(false);
        mPollThread = std::thread(&M2AccelSubHal::pollLoop, this);
        ALOGI("Initialized M2AccelSubHal (divisor=%.1f)", mDivisor);
        return Result::OK;
    }

  private:
    bool applyBatchLocked() {
        char buf[64];
        snprintf(buf, sizeof(buf), "%d,0,%lld,%lld", kAccelHandle,
                 static_cast<long long>(mSamplingPeriodNs),
                 static_cast<long long>(mMaxReportLatencyNs));
        return writeSysfs(kAccBatchPath, buf);
    }

    void stopPollThread() {
        mStopThread.store(true);
        if (mWakeFd >= 0) {
            uint64_t one = 1;
            TEMP_FAILURE_RETRY(write(mWakeFd, &one, sizeof(one)));
        }
        if (mPollThread.joinable()) {
            mPollThread.join();
        }
        std::lock_guard<std::mutex> lock(mLock);
        if (mAccFd >= 0) {
            close(mAccFd);
            mAccFd = -1;
        }
        if (mWakeFd >= 0) {
            close(mWakeFd);
            mWakeFd = -1;
        }
    }

    void pollLoop() {
        struct pollfd fds[2];
        fds[0].fd = mAccFd;
        fds[0].events = POLLIN;
        fds[1].fd = mWakeFd;
        fds[1].events = POLLIN;

        MtkSensorEvent rawEvents[32];
        std::vector<Event> outEvents;
        outEvents.reserve(32);

        while (!mStopThread.load()) {
            int ret = TEMP_FAILURE_RETRY(poll(fds, 2, -1));
            if (ret <= 0) {
                continue;
            }
            if (fds[1].revents & POLLIN) {
                break;
            }
            if (!(fds[0].revents & POLLIN)) {
                continue;
            }
            ssize_t n = TEMP_FAILURE_RETRY(read(mAccFd, rawEvents, sizeof(rawEvents)));
            if (n < static_cast<ssize_t>(sizeof(MtkSensorEvent))) {
                continue;
            }
            size_t count = static_cast<size_t>(n) / sizeof(MtkSensorEvent);
            outEvents.clear();
            for (size_t i = 0; i < count; ++i) {
                const MtkSensorEvent& raw = rawEvents[i];
                if (raw.flush_action == kDataAction) {
                    Event ev{};
                    ev.timestamp = raw.time_stamp;
                    ev.sensorHandle = kAccelHandle;
                    ev.sensorType = SensorType::ACCELEROMETER;
                    ev.u.vec3.x = static_cast<float>(raw.word[0]) / mDivisor;
                    ev.u.vec3.y = static_cast<float>(raw.word[1]) / mDivisor;
                    ev.u.vec3.z = static_cast<float>(raw.word[2]) / mDivisor;
                    ev.u.vec3.status = static_cast<SensorStatus>(raw.status);
                    outEvents.push_back(ev);
                } else if (raw.flush_action == kFlushAction) {
                    Event ev{};
                    ev.timestamp = 0;
                    ev.sensorHandle = kAccelHandle;
                    ev.sensorType = SensorType::META_DATA;
                    ev.u.meta.what = MetaDataEventType::META_DATA_FLUSH_COMPLETE;
                    outEvents.push_back(ev);
                }
            }
            if (!outEvents.empty() && mCallback != nullptr) {
                mCallback->postEvents(outEvents, mCallback->createScopedWakelock(false));
            }
        }
    }

    SensorInfo mAccelInfo{};
    std::mutex mLock;
    sp<IHalProxyCallback> mCallback;
    bool mActive = false;
    int64_t mSamplingPeriodNs = 20000000LL;  // 20 ms default
    int64_t mMaxReportLatencyNs = 0;
    float mDivisor = 1000.0f;
    int mAccFd = -1;
    int mWakeFd = -1;
    std::atomic<bool> mStopThread{false};
    std::thread mPollThread;
};

}  // namespace

extern "C" __attribute__((visibility("default"))) ISensorsSubHal* sensorsHalGetSubHal(
        uint32_t* version) {
    static M2AccelSubHal subHal;
    *version = SUB_HAL_2_0_VERSION;
    return &subHal;
}
