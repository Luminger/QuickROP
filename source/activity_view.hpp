#pragma once

#include "ui.hpp"

namespace quickrop {

enum class CheckIcon { Pending, Ok, Error };

class ActivityView {
public:
    explicit ActivityView(ui::Renderer& renderer) : renderer_(renderer) {}

    void check_icon(int cx, int cy, CheckIcon icon, int size = 36);
    void spinner(int cx, int cy, int size);

private:

    ui::Renderer& renderer_;
};

}
