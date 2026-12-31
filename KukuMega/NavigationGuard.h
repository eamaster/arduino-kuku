#pragma once
#include <stdint.h>
#include "config.h"

// Count consecutive failed escapes. A single clear echo after a pivot
// does not prove the robot made progress.
class NavigationGuard {
    uint8_t attempts_ = 0;
    uint32_t clearSince_ = 0;
    uint32_t advisedAt_ = 0;
    bool cautious_ = false;
public:
    void caution(uint32_t now) { advisedAt_ = now; cautious_ = true; }

    bool needsScan(uint16_t cm, uint32_t now) {
        if (now - advisedAt_ >= NAV_CAUTION_MS) cautious_ = false;
        if (cm < (cautious_ ? US_CLEAR_CM : US_OBSTACLE_CM)) {
            clearSince_ = now;
            return true;
        }
        if (now - clearSince_ >= NAV_CLEAR_RUN_MS) attempts_ = 0;
        return false;
    }

    bool allowRecovery(uint32_t now) {
        clearSince_ = now;
        if (attempts_ >= NAV_MAX_RECOVERIES) return false;
        ++attempts_;
        return true;
    }

    void startDrive(uint32_t now) { clearSince_ = now; }
};
