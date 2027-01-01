#include "stage_operations.hpp"

#include <gtest/gtest.h>
#include <iostream>

namespace {
using namespace quickrop;

bool delayed_share_results() {
    StageOperations ops;
    const OperationId first = ops.begin_share(StageKind::Share11812);
    if (first == 0 || !ops.running()) return false;
    ops.share_event(StageKind::Share11812, first, ShareStageState::CheckingVersion);
    if (ops.share(StageKind::Share11812).step != 1) return false;
    ops.share_event(StageKind::Share11812, first, ShareStageState::Waiting);
    if (ops.share(StageKind::Share11812).step != 2) return false;
    ops.stop(StageKind::Share11812);
    if (ops.stage_state(StageKind::Share11812) != StageState::Stopped || ops.running())
        return false;
    if (!ops.consume_worker_done()) return false;
    ops.share_event(StageKind::Share11812, first, ShareStageState::Transferring);
    ops.share_progress(StageKind::Share11812, first, {10, 100, 1});
    ops.finish(StageKind::Share11812, first, true, false);
    const ShareStageSnapshot stopped = ops.share(StageKind::Share11812);
    if (stopped.state != ShareStageState::Stopped || stopped.transfer.sent != 0 ||
        ops.consume_worker_done()) return false;
    const OperationId second = ops.begin_share(StageKind::Share11812);
    if (second <= first) return false;
    ops.finish(StageKind::Share11812, first, true, false);  // late old completion
    if (ops.share(StageKind::Share11812).state != ShareStageState::Scanning) return false;
    ops.share_event(StageKind::Share11812, second, ShareStageState::Complete);
    ops.finish(StageKind::Share11812, second, true, false);
    const ShareStageSnapshot complete = ops.share(StageKind::Share11812);
    return complete.state == ShareStageState::Complete && !ops.running() &&
        ops.stage_state(StageKind::Share11812) == StageState::Complete;
}

bool delayed_exploit_results() {
    StageOperations ops;
    ops.set_exploit_searching();
    if (ops.exploit().state != ExploitStageState::Searching) return false;
    ops.set_exploit_host_found(true);
    if (ops.exploit().state != ExploitStageState::Ready) return false;
    const OperationId first = ops.begin_exploit();
    if (first == 0 || ops.exploit().state != ExploitStageState::Running) return false;
    ops.exploit_phase(first, 1);
    ops.exploit_phase(first + 1, 4);  // stale operation
    if (ops.exploit().completed_phases != 1) return false;
    ops.stop(StageKind::Exploit11812);
    if (ops.exploit().state != ExploitStageState::Stopped || ops.running()) return false;
    ops.exploit_phase(first, 5);
    ops.finish(StageKind::Exploit11812, first, true, false);
    if (ops.exploit().state != ExploitStageState::Stopped || ops.exploit().succeeded)
        return false;
    const OperationId second = ops.begin_exploit();
    if (second <= first) return false;
    ops.exploit_phase(second, 2);
    ops.finish(StageKind::Exploit11812, first, true, false);
    if (ops.exploit().state != ExploitStageState::Running ||
        ops.exploit().completed_phases != 2) return false;
    ops.finish(StageKind::Exploit11812, second, false, false);
    return ops.exploit().state == ExploitStageState::Failed &&
        !ops.exploit().succeeded && !ops.running();
}

bool failure_and_reset() {
    StageOperations ops;
    const OperationId op = ops.begin_share(StageKind::Share12662);
    if (op == 0) return false;
    ops.fail(StageKind::Share12662);
    if (ops.share(StageKind::Share12662).state != ShareStageState::Failed ||
        ops.consume_worker_done()->operation != 0) return false;
    ops.reset(StageKind::Share12662);
    return ops.share(StageKind::Share12662).state == ShareStageState::Idle &&
        ops.stage_state(StageKind::Share12662) == StageState::Idle;
}
}

TEST(StageOperations, DelayedShareResults) {
    EXPECT_TRUE(delayed_share_results());
}

TEST(StageOperations, DelayedExploitResults) {
    EXPECT_TRUE(delayed_exploit_results());
}

TEST(StageOperations, FailureAndReset) {
    EXPECT_TRUE(failure_and_reset());
}

TEST(StageOperations, PayloadProgressIsScopedToCurrentStaging) {
    StageOperations ops;
    const OperationId first = ops.begin_exploit();
    ops.exploit_staging_progress(first, 100, 800);
    EXPECT_EQ(ops.exploit().payload_bytes, 0U);
    ops.exploit_phase(first, 4);
    ops.exploit_staging_progress(first, 0, 800);
    ops.exploit_staging_progress(first, 100, 800);
    ops.exploit_staging_progress(first, 50, 800);
    ops.exploit_staging_progress(first, 200, 400);
    ops.exploit_staging_progress(first, 900, 800);
    ops.exploit_staging_progress(first + 1, 200, 800);
    EXPECT_EQ(ops.exploit().staged_bytes, 100U);
    EXPECT_EQ(ops.exploit().payload_bytes, 800U);
    ops.exploit_phase(first, 5);
    ops.exploit_staging_progress(first, 300, 800);
    EXPECT_EQ(ops.exploit().staged_bytes, 100U);
    ops.finish(StageKind::Exploit11812, first, false, false);
    const OperationId second = ops.begin_exploit();
    EXPECT_EQ(ops.exploit().staged_bytes, 0U);
    EXPECT_EQ(ops.exploit().payload_bytes, 0U);
    ops.exploit_staging_progress(first, 800, 800);
    EXPECT_EQ(ops.exploit().payload_bytes, 0U);
    EXPECT_GT(second, first);
}
