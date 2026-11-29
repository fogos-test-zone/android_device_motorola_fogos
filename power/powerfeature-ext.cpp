/*
 * SPDX-FileCopyrightText: 2026 The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "vendor.aospa.power-service-ext"

#include <aidl/vendor/aospa/power/Feature.h>
#include <android-base/file.h>
#include <android-base/logging.h>

#include <mutex>

namespace aidl {
namespace vendor {
namespace aospa {
namespace power {

namespace {

// Both Chipone (cts_sysfs.c) and Ilitek (ilitek_v3_node.c) parse the gesture sysfs
// node with sscanf("%d") and match 0x31 (49) / 0x30 (48); Ilitek rejects "1"/"0".
constexpr const char kTouchGesturePath[] = "/sys/class/touchscreen/primary/gesture";
constexpr const char kDoubleTapEnableVal[] = "49";
constexpr const char kDoubleTapDisableVal[] = "48";
constexpr int kRetryMaxAttempts = 60;
constexpr long kRetryDelayNs = 250000000L;  // 250ms, up to 15s for deferred touch probe

std::mutex gStateMutex;
bool gGesturesEnabled = true;
bool gDoubleTapEnabled = false;
bool gStateSynced = true;
bool gRetryActive = false;
unsigned long long gStateGeneration = 0;

void* retryDoubleTapWorker(void*) {
    for (int attempt = 0; attempt < kRetryMaxAttempts; ++attempt) {
        struct timespec ts{0, kRetryDelayNs};
        nanosleep(&ts, nullptr);

        unsigned long long genSnapshot = 0;
        const char* value = kDoubleTapDisableVal;
        {
            std::lock_guard<std::mutex> lock(gStateMutex);
            if (gStateSynced) {
                gRetryActive = false;
                return nullptr;
            }
            genSnapshot = gStateGeneration;
            value = (gGesturesEnabled && gDoubleTapEnabled)
                    ? kDoubleTapEnableVal
                    : kDoubleTapDisableVal;
        }

        if (android::base::WriteStringToFile(value, kTouchGesturePath, true)) {
            std::lock_guard<std::mutex> lock(gStateMutex);
            if (gStateGeneration == genSnapshot) {
                gStateSynced = true;
                gRetryActive = false;
                return nullptr;
            }
        }
    }
    std::lock_guard<std::mutex> lock(gStateMutex);
    gRetryActive = false;
    PLOG(ERROR) << "Timed out writing " << kTouchGesturePath;
    return nullptr;
}

void updateDoubleTapNodeLocked() {
    ++gStateGeneration;
    const char* value = (gGesturesEnabled && gDoubleTapEnabled)
            ? kDoubleTapEnableVal
            : kDoubleTapDisableVal;
    if (android::base::WriteStringToFile(value, kTouchGesturePath, true)) {
        gStateSynced = true;
        return;
    }
    gStateSynced = false;
    PLOG(WARNING) << "Failed to write " << value << " to " << kTouchGesturePath
                  << "; retrying asynchronously";
    if (!gRetryActive) {
        pthread_t tid;
        if (pthread_create(&tid, nullptr, retryDoubleTapWorker, nullptr) == 0) {
            pthread_detach(tid);
            gRetryActive = true;
        }
    }
}

}  // namespace

bool setDeviceSpecificFeature(Feature feature, bool enabled) {
    std::lock_guard<std::mutex> lock(gStateMutex);
    switch (feature) {
        case Feature::GESTURES:
            gGesturesEnabled = enabled;
            updateDoubleTapNodeLocked();
            return true;
        case Feature::DOUBLE_TAP:
            gDoubleTapEnabled = enabled;
            updateDoubleTapNodeLocked();
            return true;
        default:
            return false;
    }
}

}  // namespace power
}  // namespace aospa
}  // namespace vendor
}  // namespace aidl
