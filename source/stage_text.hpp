#pragma once

#include <string>

namespace quickrop {

struct StepLine {
    std::string text;
};

struct PhaseLine {
    std::string text;
    bool done = false;
    bool current = false;
    bool stopped = false;
};

}
