#pragma once

#include "activity_view.hpp"
#include "app_screen.hpp"
#include "log_store.hpp"
#include "screen_controller.hpp"
#include "screen_flow.hpp"
#include "session.hpp"
#include "step_views.hpp"
#include "ui.hpp"
#include "workflow.hpp"

#include <SDL.h>
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <switch.h>

namespace quickrop {

class App {
public:
    App();
    int run();

private:
    bool init();
    void shutdown();
    void begin_session_log();
    void refresh_log_view();
    void handle_events();
    void handle_touch(bool touching, int x, int y);
    void handle_modal_pad(u64 down);
    void handle_host_pad(u64 down);
    void handle_modal_key(SDL_Keycode key, ModalKind route);
    void handle_host_key(SDL_Keycode key);
    std::optional<std::string> prompt_payload_dir();
    void handle_tap(int x, int y);
    void draw_glyph(int cx, int cy, const std::string& label);
    void draw();
    void draw_header(const BusinessSnapshot& snapshot);
    void draw_title();
    void draw_footer();
    void draw_confirmation();
    void draw_log_modal();
    void toggle_theme();
    void open_confirmation(ConfirmationAction action);
    void apply_modal(const ModalResult& result);
    void draw_button(const Button& button, bool focused);

    ui::Renderer renderer_;
    ActivityView activity_view_{renderer_};
    int frame_ = 0;
    bool scan_started_ = false;
    bool quit_ = false;
    bool dark_ = true;
    bool touch_down_ = false;
    bool log_dragging_ = false;
    int log_drag_accum_ = 0;
    int touch_last_y_ = 0;
    int stick_dir_ = 0;
    int log_stick_dir_ = 0;
    bool stick_dir_vertical_ = false;
    u64 stick_next_ns_ = 0;
    u64 log_stick_next_ns_ = 0;
    PadState pad_{};

    // Destruction is reverse declaration order: workflow, session, snapshot, log store.
    // Session and Workflow callbacks therefore stay valid through their own destructors.
    LogStore log_store_;
    LogSnapshot log_snapshot_;
    Session session_{log_store_};
    Workflow workflow_;
};

} // namespace quickrop
