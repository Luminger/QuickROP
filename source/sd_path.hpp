#pragma once

#include <string>

namespace quickrop {

// SD-card paths come back from the filesystem rooted at "/" (e.g. /QuickROP/...).
// The UI and the logs always show them with the "sdmc:" mount prefix so it is never
// ambiguous which device a path lives on. Paths that already carry a mount prefix
// (sdmc:, user0:, romfs:) or are a bare relative name are returned unchanged.
inline std::string sd_display(const std::string& path) {
    if (!path.empty() && path.front() == '/') return "sdmc:" + path;
    return path;
}

} // namespace quickrop
