#include "activity_view.hpp"

#include <cmath>

namespace quickrop {

void ActivityView::check_icon(int cx, int cy, CheckIcon icon, int size) {
    if (icon == CheckIcon::Pending) {
        spinner(cx, cy, size);
        return;
    }
    renderer_.image(icon == CheckIcon::Ok ? "romfs:/icons/status_ok.png" :
                                      "romfs:/icons/status_error.png", cx, cy, size);
}

void ActivityView::spinner(int cx, int cy, int size) {
    const double now = static_cast<double>(SDL_GetTicks()) / 1000.0;
    // Step in 1/12 turns so the bright spoke snaps spoke-to-spoke, the way a
    // discrete activity indicator reads, rather than smearing between them.
    const double angle = std::floor(std::fmod(now * 12.0, 12.0)) * 30.0;
    // The blue spokes vanish on the dark surface, so dark mode gets lighter ones.
    const char* image = renderer_.colors().dark ? "romfs:/icons/status_spinner_dark.png" :
                                             "romfs:/icons/status_spinner.png";
    renderer_.image(image, cx, cy, size, angle);
}

}
