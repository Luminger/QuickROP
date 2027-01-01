#include "app.hpp"
#include "app_layout.hpp"
#include "backend.hpp"
#include "pack_plan.hpp"

#include <ctime>
#include <string_view>

namespace quickrop {
namespace {

static_assert(route_for_version(backend::MinecraftSupport::OlderThan11812) ==
              EntryRoute::Share11812);
static_assert(route_for_version(backend::MinecraftSupport::Exact11812) ==
              EntryRoute::Exploit11812);
static_assert(route_for_version(backend::MinecraftSupport::Between) ==
              EntryRoute::Share12662);
static_assert(route_for_version(backend::MinecraftSupport::Exact12662) == EntryRoute::Done);
static_assert(route_for_version(backend::MinecraftSupport::NewerThan12662) == EntryRoute::Done);
static_assert(route_for_version(backend::MinecraftSupport::Unknown) == EntryRoute::Done);

std::string_view hardware_model_name(SetSysProductModel model) {
    switch (model) {
        case SetSysProductModel_Nx: return "original (Erista)";
        case SetSysProductModel_Copper: return "Erista devkit";
        case SetSysProductModel_Iowa: return "Mariko";
        case SetSysProductModel_Hoag: return "Switch Lite (Mariko)";
        case SetSysProductModel_Calcio: return "Mariko devkit";
        case SetSysProductModel_Aula: return "OLED (Mariko)";
        default: return "unknown model";
    }
}

std::string system_info() {
    if (R_FAILED(setsysInitialize())) return "Console: firmware/model unavailable";
    SetSysFirmwareVersion firmware{};
    const bool have_firmware = R_SUCCEEDED(setsysGetFirmwareVersion(&firmware));
    SetSysProductModel model = SetSysProductModel_Invalid;
    setsysGetProductModel(&model);
    setsysExit();
    const std::string version = have_firmware ? firmware.display_version : "unknown";
    return std::string("Console: ") + std::string(hardware_model_name(model)) +
           ", firmware " + version;
}

} // namespace

App::App()
    : workflow_(session_, "payload", WorkflowHooks{
          [this] { return prompt_payload_dir(); }}) {
    log_store_.set_failure_callback([&session = session_] { session.request_stop(); });
}

int App::run() {
    if (!init()) {
        shutdown();
        return 1;
    }
    workflow_.initialize();
    while (!quit_ && appletMainLoop()) {
        workflow_.poll(monotonic_ms());
        handle_events();
        refresh_log_view();
        draw();
        renderer_.present();
        ++frame_;
        if (!scan_started_ && frame_ >= 2) {
            scan_started_ = true;
            workflow_.begin_checklist_scan();
        }
    }
    session_.cancel_worker(std::nullopt);
    session_.cancel_checklist_scan();
    session_.cancel_target_scan();
    log_store_.shutdown();
    shutdown();
    return 0;
}

bool App::init() {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad_);
    hidInitializeTouchScreen();
    if (!renderer_.init()) return false;
    // Rasterize the log modal's large surfaces before hashing can contend for CPU and SD.
    for (const bool dark : {false, true}) {
        renderer_.set_dark(dark);
        LogView(renderer_).prewarm();
    }
    renderer_.set_dark(dark_);
    begin_session_log();
    return true;
}

void App::begin_session_log() {
    std::string log_error;
    if (log_store_.begin_session(log_error)) {
        log_store_.append("QuickROP v" QUICKROP_VERSION " started.", false);
        log_store_.append("This tool is free and open source, download it at: "
                          "https://github.com/Luminger/QuickROP", false);
        log_store_.append(system_info(), false);
    } else {
        log_store_.append("SD-card log unavailable: " + log_error, true);
    }
}

void App::shutdown() {
    renderer_.shutdown();
}

void App::toggle_theme() {
    dark_ = !dark_;
    renderer_.set_dark(dark_);
}

} // namespace quickrop
