/*
 * SPDX-FileCopyrightText: 2026 The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "QTI PowerHAL"

#include <aidl/android/hardware/power/Mode.h>
#include <android-base/file.h>
#include <android-base/logging.h>
#include <pthread.h>
#include <time.h>

using ::aidl::android::hardware::power::Mode;

namespace {

// Both Chipone (cts_sysfs.c) and Ilitek (ilitek_v3_node.c) parse the gesture sysfs
// node with sscanf("%d") and match 0x31 (49) / 0x30 (48); Ilitek rejects "1"/"0".
constexpr const char kTouchGesturePath[] = "/sys/class/touchscreen/primary/gesture";
constexpr const char kDoubleTapEnableVal[] = "49";
constexpr const char kDoubleTapDisableVal[] = "48";
constexpr int kRetryMaxAttempts = 60;
constexpr long kRetryDelayNs = 250000000L;

pthread_mutex_t gModeMutex = PTHREAD_MUTEX_INITIALIZER;
bool gModeDesiredEnabled = false;
bool gModeSynced = true;
bool gModeRetryActive = false;
unsigned long long gModeGeneration = 0;

void* retryDoubleTapModeWorker(void*) {
    for (int attempt = 0; attempt < kRetryMaxAttempts; ++attempt) {
        struct timespec ts{0, kRetryDelayNs};
        nanosleep(&ts, nullptr);

        pthread_mutex_lock(&gModeMutex);
        if (gModeSynced) {
            gModeRetryActive = false;
            pthread_mutex_unlock(&gModeMutex);
            return nullptr;
        }
        const unsigned long long genSnapshot = gModeGeneration;
        const char* value = gModeDesiredEnabled ? kDoubleTapEnableVal : kDoubleTapDisableVal;
        pthread_mutex_unlock(&gModeMutex);

        if (android::base::WriteStringToFile(value, kTouchGesturePath, true)) {
            pthread_mutex_lock(&gModeMutex);
            if (gModeGeneration == genSnapshot) {
                gModeSynced = true;
                gModeRetryActive = false;
                pthread_mutex_unlock(&gModeMutex);
                return nullptr;
            }
            pthread_mutex_unlock(&gModeMutex);
        }
    }
    pthread_mutex_lock(&gModeMutex);
    gModeRetryActive = false;
    pthread_mutex_unlock(&gModeMutex);
    PLOG(ERROR) << "Timed out writing " << kTouchGesturePath;
    return nullptr;
}

}  // namespace

bool setDeviceSpecificMode(Mode type, bool enabled) {
    if (type != Mode::DOUBLE_TAP_TO_WAKE) {
        return false;
    }
    const char* value = enabled ? kDoubleTapEnableVal : kDoubleTapDisableVal;
    pthread_mutex_lock(&gModeMutex);
    ++gModeGeneration;
    gModeDesiredEnabled = enabled;
    if (android::base::WriteStringToFile(value, kTouchGesturePath, true)) {
        gModeSynced = true;
        pthread_mutex_unlock(&gModeMutex);
        return true;
    }
    gModeSynced = false;
    PLOG(WARNING) << "Failed to write " << value << " to " << kTouchGesturePath
                  << "; retrying asynchronously";
    if (!gModeRetryActive) {
        pthread_t tid;
        if (pthread_create(&tid, nullptr, retryDoubleTapModeWorker, nullptr) == 0) {
            pthread_detach(tid);
            gModeRetryActive = true;
        }
    }
    pthread_mutex_unlock(&gModeMutex);
    return true;
}

bool isDeviceSpecificModeSupported(Mode type, bool* _aidl_return) {
    if (type == Mode::DOUBLE_TAP_TO_WAKE) {
        *_aidl_return = true;
        return true;
    }
    return false;
}


