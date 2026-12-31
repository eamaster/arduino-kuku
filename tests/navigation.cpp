#include "../KukuMega/NavigationGuard.h"
#include <cassert>
int main() {
    NavigationGuard guard;
    assert(guard.needsScan(0, 0));
    assert(!guard.needsScan(US_OBSTACLE_CM, 0));
    const uint32_t nearWrap = UINT32_MAX - 50;
    guard.caution(nearWrap);
    assert(guard.needsScan(US_OBSTACLE_CM, 10));
    assert(!guard.needsScan(US_OBSTACLE_CM, nearWrap + uint32_t(NAV_CAUTION_MS)));
    for (int i = 0; i < NAV_MAX_RECOVERIES; i++) {
        assert(guard.allowRecovery(100));
        guard.startDrive(200);
        guard.needsScan(US_CLEAR_CM, 201);
    }
    assert(!guard.allowRecovery(300));
    guard.needsScan(US_CLEAR_CM, 300 + NAV_CLEAR_RUN_MS);
    assert(guard.allowRecovery(400 + NAV_CLEAR_RUN_MS));
}
