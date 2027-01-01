#include "app.hpp"
#include "scope_exit.hpp"
#include "startup_mounts.hpp"

#include <cstdio>

#include <switch.h>

namespace {

int show_mount_failure(const char* resource, Result result) {
    PrintConsole* console = consoleInit(nullptr);
    if (!console) return 1;
    quickrop::ScopeExit console_guard{[console] { consoleExit(console); }};

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad{};
    padInitializeDefault(&pad);
    std::printf("QuickROP could not access %s (0x%08X).\n", resource, result);
    std::printf("Check the SD card and QuickROP files, then restart.\n");
    std::printf("Press B or + to return to hbmenu.\n");
    std::fflush(stdout);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & (HidNpadButton_B | HidNpadButton_Plus)) break;
        consoleUpdate(console);
        svcSleepThread(16'000'000LL);
    }
    return 1;
}

}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    Result romfs_result = 0;
    Result sd_result = 0;
    const quickrop::MountFailure failure = quickrop::start_mounts(
        [&] {
            romfs_result = romfsInit();
            return R_SUCCEEDED(romfs_result);
        },
        [&] {
            sd_result = fsdevMountSdmc();
            return R_SUCCEEDED(sd_result);
        },
        [&] {
            FsFileSystem* filesystem = fsdevGetDeviceFileSystem("sdmc");
            if (!filesystem) return false;
            FsDirEntryType type{};
            const Result check = fsFsGetEntryType(filesystem, "/", &type);
            if (R_FAILED(check)) {
                sd_result = check;
                return false;
            }
            if (type != FsDirEntryType_Dir) {
                sd_result = MAKERESULT(Module_Libnx, LibnxError_IoError);
                return false;
            }
            return true;
        },
        [] { romfsExit(); },
        [] { fsdevUnmountAll(); });
    if (failure == quickrop::MountFailure::Romfs) {
        return show_mount_failure("ROMFS", romfs_result);
    }
    if (failure == quickrop::MountFailure::Sd) {
        return show_mount_failure("the SD card", sd_result);
    }
    quickrop::ScopeExit romfs{[] { romfsExit(); }};
    quickrop::ScopeExit sd{[] { fsdevUnmountAll(); }};
    quickrop::App app;
    return app.run();
}
