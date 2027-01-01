#pragma once

namespace quickrop {

enum class MountFailure {
    None,
    Romfs,
    Sd,
};

template <typename InitRomfs, typename InitSd, typename SdAvailable,
          typename ExitRomfs, typename ExitSd>
MountFailure start_mounts(InitRomfs init_romfs, InitSd init_sd, SdAvailable sd_available,
                          ExitRomfs exit_romfs, ExitSd exit_sd) {
    if (!init_romfs()) return MountFailure::Romfs;
    if (!sd_available()) {
        const bool mounted = init_sd();
        if (!mounted && !sd_available()) {
            exit_sd();
            exit_romfs();
            return MountFailure::Sd;
        }
    }
    if (!sd_available()) {
        exit_sd();
        exit_romfs();
        return MountFailure::Sd;
    }
    return MountFailure::None;
}

} // namespace quickrop
