#pragma once

#include "activity_view.hpp"
#include "log_line.hpp"
#include "stage_view.hpp"

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace quickrop {

enum class ChecklistTone { Pending, Error, Success, Muted };

struct ChecklistRow {
    std::string title;
    std::string description;
    std::string status;
    CheckIcon icon = CheckIcon::Pending;
    ChecklistTone tone = ChecklistTone::Pending;
};

struct ChecklistModel {
    std::vector<ChecklistRow> rows;
};

struct ZipRow {
    std::string title;
    std::string path;
    bool named = false;
    bool selected = false;
    bool focused = false;
};

struct ZipModel {
    std::vector<ZipRow> rows;
    size_t first_visible = 0;
    std::string destination;
    bool change_focused = false;
};

struct TargetRow {
    std::string title;
    std::string kind;
    std::string detail;
    bool selected = false;
    bool focused = false;
};

struct TargetModel {
    std::vector<TargetRow> rows;
    std::string error;
    size_t first_visible = 0;
    bool scanning = false;
};

struct ShareModel {
    std::string unavailable_reason;
    std::vector<StepLine> steps;
    std::string caution;
    std::vector<PhaseLine> phases;
};

struct ExploitModel {
    std::string unavailable_reason;
    std::vector<StepLine> steps;
    std::vector<PhaseLine> phases;
    std::string caution;
};

struct DoneResult {
    std::string detail;
    bool ok = false;   // green tick
    bool bad = false;  // red cross (failed/stopped); neither means "not run"
};

struct DoneModel {
    DoneResult share_11812;
    DoneResult save_write;
    DoneResult share_12662;
};

class ChecklistView {
public:
    ChecklistView(ui::Renderer& renderer, ActivityView& activity)
        : renderer_(renderer), activity_view_(activity) {}
    void draw(const ChecklistModel& model);

private:
    ui::Renderer& renderer_;
    ActivityView& activity_view_;
};

class ZipView {
public:
    explicit ZipView(ui::Renderer& renderer) : renderer_(renderer) {}
    void draw(const ZipModel& model);

private:
    ui::Renderer& renderer_;
};

class TargetView {
public:
    TargetView(ui::Renderer& renderer, ActivityView& activity, StageView& stage)
        : renderer_(renderer), activity_view_(activity), stage_(stage) {}
    void draw(const TargetModel& model);

private:
    ui::Renderer& renderer_;
    ActivityView& activity_view_;
    StageView& stage_;
};

class ShareView {
public:
    explicit ShareView(StageView& stage) : stage_(stage) {}
    void draw(const ShareModel& model);

private:
    StageView& stage_;
};

class ExploitView {
public:
    explicit ExploitView(StageView& stage) : stage_(stage) {}
    void draw(const ExploitModel& model);

private:
    StageView& stage_;
};

struct ConfirmationModel {
    std::string title;
    std::string detail;
    bool yes_focused;
};

class ConfirmationView {
public:
    explicit ConfirmationView(ui::Renderer& renderer) : renderer_(renderer) {}
    void draw(const ConfirmationModel& model);

private:
    ui::Renderer& renderer_;
};

struct LogModel {
    std::string title;
    std::string path;  // where the execution log is written on the SD card
    const std::vector<LogLine>& lines;
    int first_visible;
};

class LogView {
public:
    explicit LogView(ui::Renderer& renderer) : renderer_(renderer) {}
    void prewarm();
    int visible_lines(const std::vector<LogLine>& lines);
    void draw(const LogModel& model);

private:
    ui::Renderer& renderer_;
};

class DoneView {
public:
    DoneView(ui::Renderer& renderer, StageView& stage)
        : renderer_(renderer), stage_(stage) {}
    void draw(const DoneModel& model);

private:
    ui::Renderer& renderer_;
    StageView& stage_;
};

} // namespace quickrop
