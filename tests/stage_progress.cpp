#include "run_state.hpp"
#include "stage_progress.hpp"

#include <gtest/gtest.h>
#include <iostream>
#include <string>
#include <string_view>
#include <type_traits>

namespace {

using namespace quickrop;

bool check_amounts() {
    return progress::mebibytes(0) == "0" &&
           progress::mebibytes(1024ull * 1024ull) == "1" &&
           progress::mebibytes(1024ull * 1024ull * 1024ull) == "1,024" &&
           progress::amount_text(431ull * 1024ull * 1024ull, 1024ull * 1024ull * 1024ull) ==
               "431 of 1,024 MiB" &&
           progress::amount_text(5ull * 1024ull * 1024ull, 0) == "5 MiB sent";
}

bool check_rate() {
    const uint64_t sent = 431ull * 1024ull * 1024ull;
    return progress::rate_text(sent, 176000) == "2.4 MiB/s" &&
           progress::rate_text(sent, 500).empty() &&
           progress::rate_text(0, 176000).empty();
}

bool check_phases() {
    return exploit::kRunPhaseCount == 8 &&
           exploit::RunPolicy::completed_phases(exploit::RunStage::Connected) + 2 == 3 &&
           exploit::RunPolicy::completed_phases(exploit::RunStage::ReportsVerified) + 3 ==
               exploit::kRunPhaseCount &&
           exploit::RunPolicy::completed_phases(exploit::RunStage::Failed) == 0;
}

} // namespace

TEST(StageProgress, StageNamesAreStringViews) {
    static_assert(std::is_same_v<decltype(exploit::RunPolicy::name(
                      exploit::RunStage::Connected)), std::string_view>);
}

TEST(StageProgress, Amounts) {
    EXPECT_TRUE(check_amounts());
}

TEST(StageProgress, Rate) {
    EXPECT_TRUE(check_rate());
}

TEST(StageProgress, Phases) {
    EXPECT_TRUE(check_phases());
}
