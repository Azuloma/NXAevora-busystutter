// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 the NXAevora contributors
// The Game page of the engine menu (engine_menu_game.h). The card's labels, the play time, the title ID formats and
// the save states' texts are pure; the card reads its values one time, at the first draw of the page, and the Pause
// switch, the Exit request and the save states' requests ask the frontend's thread, where the game's pause, g_quit and
// the slots belong.

#include "nx/gpu/vk/engine_menu_game.h"

#include <cstdio>

namespace {

const char* const kRowLabels[ENGINE_MENU_GAME_ROW_COUNT] = {
    "Title", "Version", "Title ID", "Content", "Play time", "Build",
};

// 1000000000 nanoseconds in a second, 60 seconds in a minute and 60 minutes in an hour.
constexpr uint64_t kNanosecondsPerSecond = 1000000000ull;
constexpr uint64_t kSecondsPerMinute = 60ull;
constexpr uint64_t kMinutesPerHour = 60ull;
constexpr uint64_t kSecondsPerHour = kSecondsPerMinute * kMinutesPerHour;

// The texts of the save states' dialogs, as the mockup has them.
const char* const kSlotAutoName = "Auto";
const char* const kLoadBodyFirst = "The game goes back to that point.";
const char* const kLoadBodyBackup = "The Auto slot first keeps the current game.";

} // namespace

const char* EngineMenuGameRowLabel(int row) {
    if (row < 0 || row >= ENGINE_MENU_GAME_ROW_COUNT) return "";
    return kRowLabels[row];
}

void EngineMenuGamePlayTime(uint64_t ns, char* out, size_t size) {
    if (out == nullptr || size == 0) return;
    const uint64_t seconds = ns / kNanosecondsPerSecond;
    std::snprintf(out, size, "%llu:%02llu:%02llu", (unsigned long long)(seconds / kSecondsPerHour),
                  (unsigned long long)(seconds / kSecondsPerMinute % kMinutesPerHour),
                  (unsigned long long)(seconds % kSecondsPerMinute));
}

void EngineMenuGameTitleId(uint64_t id, char* out, size_t size) {
    if (out == nullptr || size == 0) return;
    std::snprintf(out, size, "%016llX", (unsigned long long)id);
}

void EngineMenuGameSlotName(int slot, char* out, size_t size) {
    if (out == nullptr || size == 0) return;
    if (slot < 0 || slot >= STATE_SLOTS_MAX) {
        out[0] = '\0';
        return;
    }
    if (slot == 0)
        std::snprintf(out, size, "%s", kSlotAutoName);
    else
        std::snprintf(out, size, "Slot %d", slot);
}

int EngineMenuGameSlotActions(int slot, const StateSlotCopy* copy, bool load_supported) {
    int actions = slot != 0 ? ENGINE_MENU_SLOT_SAVE : 0;
    if (copy == nullptr || copy->used == 0) return actions;
    actions |= ENGINE_MENU_SLOT_DELETE;
    if (load_supported && copy->why[0] == '\0') actions |= ENGINE_MENU_SLOT_LOAD;
    return actions;
}

void EngineMenuGameLoadTitle(int slot, char* out, size_t size) {
    char name[16];
    if (out == nullptr || size == 0) return;
    EngineMenuGameSlotName(slot, name, sizeof name);
    std::snprintf(out, size, "Load %s?", name);
}

void EngineMenuGameDeleteTitle(int slot, char* out, size_t size) {
    char name[16];
    if (out == nullptr || size == 0) return;
    EngineMenuGameSlotName(slot, name, sizeof name);
    std::snprintf(out, size, "Delete %s?", name);
}

void EngineMenuGameLoadBody(int slot, int auto_backup, char* out, size_t size) {
    int written;
    if (out == nullptr || size == 0) return;
    written = std::snprintf(out, size, "%s", kLoadBodyFirst);
    if (written < 0 || static_cast<size_t>(written) >= size) return;
    if (auto_backup != 0 && slot != 0)
        std::snprintf(out + written, size - static_cast<size_t>(written), "\n%s", kLoadBodyBackup);
}

void EngineMenuGameCellUv(int cell, float* u0, float* v0, float* u1, float* v1) {
    int column, row;
    if (u0 == nullptr || v0 == nullptr || u1 == nullptr || v1 == nullptr) return;
    *u0 = 0.0f;
    *v0 = 0.0f;
    *u1 = 0.0f;
    *v1 = 0.0f;
    if (cell < 0 || cell >= ENGINE_MENU_THUMB_CELLS) return;
    column = cell % ENGINE_MENU_THUMB_COLUMNS;
    row = cell / ENGINE_MENU_THUMB_COLUMNS;
    *u0 = static_cast<float>(column) / static_cast<float>(ENGINE_MENU_THUMB_COLUMNS);
    *v0 = static_cast<float>(row) / static_cast<float>(ENGINE_MENU_THUMB_ROWS);
    *u1 = static_cast<float>(column + 1) / static_cast<float>(ENGINE_MENU_THUMB_COLUMNS);
    *v1 = static_cast<float>(row + 1) / static_cast<float>(ENGINE_MENU_THUMB_ROWS);
}

#ifndef ENGINE_MENU_PURE_TEST

#include "imgui.h"
#include "nx/gpu/vk/engine_menu_controls.h"
#include "nx/gpu/vk/engine_menu_debug.h"
#include "nx/gpu/vk/imgui_glue.h"
#include "nx/gpu/vk/imgui_settings.h"
#include "nx/gpu/vk/md3/md3_theme.h"
#include "nx/gpu/vk/md3/md3_widgets.h"
// The runtime's headers hold C functions and have no extern "C" guard: a C++ unit needs the block. The other runtime
// headers cannot be included here, because cpu.h is C only: engine_menu_game.h declares the calls instead.
extern "C" {
#include "nx/runtime/platform/log.h"
#include "common/utilities/build_info.h"
}

namespace {

// The largest value text of the card, and a line of a label and a value.
constexpr int kTextMax = 256;
constexpr int kVersionMax = 16;
constexpr int kBuildMax = 192;
// 16 hex digits and the 0 after them.
constexpr int kTitleIdMax = 17;
constexpr int kLineMax = kTextMax + kTitleIdMax;
// A play time of many hours still has room, with the colons and the two-digit minutes and seconds.
constexpr int kPlayTimeMax = 32;

const char* const kUnknown = "Unknown";
const char* const kBaseGame = "Base game";
const char* const kGameCardId = "##game_card";
const char* const kExitDialogId = "exit_dialog";
const char* const kPauseLabel = "Pause";
const char* const kPauseHelp = "Freezes the game behind the panel";
const char* const kExitLabel = "Exit game";
const char* const kExitHeader = "Exit the game?";
const char* const kExitBody = "The game closes. Unsaved progress is lost.";
constexpr float kDialogWidthPx = 300.0f;

// The save states' card and its dialogs, in the mockup's texts.
const char* const kSaveStatesCardId = "##save_states_card";
const char* const kSaveStatesTitle = "Save states";
const char* const kHotkeyHint = "F7 saves, F8 loads and F9 selects the next slot.";
const char* const kSlotEmpty = "Empty";
const char* const kSlotSaveLabel = "Save";
const char* const kSlotLoadLabel = "Load";
const char* const kSlotDeleteLabel = "Delete";
const char* const kSlotCancelLabel = "Cancel";
const char* const kSlotDeleteBody = "This cannot be undone.";
const char* const kSlotLoadDialogId = "slot_load_dialog";
const char* const kSlotDeleteDialogId = "slot_delete_dialog";
const char* const kStateSlotsKey = "state_slots";
const char* const kStateSlotsLabel = "Slots";
const char* const kStateSlotsHelp = "The number of save state slots";
const char* const kAutoBackupKey = "state_auto_backup";
const char* const kAutoBackupLabel = "Auto backup";
const char* const kAutoBackupHelp = "Before a load, the Auto slot keeps the current game";
constexpr float kSlotDialogWidthPx = 340.0f;

// The Input card: the input_mode setting row (settings.txt: g_game_ini).
const char* const kInputCardId = "##game_input_card";
const char* const kInputTitle = "Input";
const char* const kInputModeKey = "input_mode";

constexpr int kSlotNameMax = 16;
constexpr int kSlotTitleMax = 32;
constexpr int kSlotBodyMax = 160;
constexpr int kSlotsLogMax = 1;

// The values of the card that do not change during a run, read at its first draw.
struct GameInfo {
    bool loaded;
    char title[kTextMax];
    char version[kVersionMax];
    char title_id[kTitleIdMax];
    char content[kTextMax];
    char build[kBuildMax];
};

GameInfo g_info;

// The slots as last copied, in the page's own buffers, and the setting that the copy follows.
StateSlotCopy g_slots[STATE_SLOTS_MAX];
unsigned g_slots_generation;
int g_slot_count;
int g_selected_slot;
int g_slots_setting = -1; // the state_slots value of the last copy: -1 asks the first one
bool g_slots_failed;      // the last copy was refused: the page draws no slot

// The dialog that a button of the selected slot asks for.
enum class SlotDialog { None, Load, Delete };
SlotDialog g_slot_dialog = SlotDialog::None;

const char* TextOrUnknown(const char* text) {
    return text != nullptr && text[0] != '\0' ? text : kUnknown;
}

void LoadGameInfo(GameInfo* info) {
    EngineMenuGameCard game{};
    EngineMenuGameCardLoad(&game);
    std::snprintf(info->title, sizeof info->title, "%s", TextOrUnknown(game.title));
    std::snprintf(info->version, sizeof info->version, "%s", TextOrUnknown(game.version));
    if (game.title_id != 0)
        EngineMenuGameTitleId(game.title_id, info->title_id, sizeof info->title_id);
    else
        std::snprintf(info->title_id, sizeof info->title_id, "%s", kUnknown);
    std::snprintf(info->content, sizeof info->content, "%s", game.content[0] != '\0' ? game.content : kBaseGame);
    std::snprintf(info->build, sizeof info->build, "%s", TextOrUnknown(snx_build_info()));
    info->loaded = true;
}

const GameInfo& GameInfoNow() {
    if (!g_info.loaded) LoadGameInfo(&g_info);
    return g_info;
}

// A line of the read-only card: the label and the value, as the mockup's InfoRow and the Debug page's cards show.
void DrawInfoRow(int row, const char* value) {
    char line[kLineMax];
    std::snprintf(line, sizeof line, "%-12s %s", EngineMenuGameRowLabel(row),
                  value != nullptr ? value : kUnknown);
    md3::BodyText(line);
}

void DrawGameCard() {
    const GameInfo& info = GameInfoNow();
    char play_time[kPlayTimeMax];
    EngineMenuGamePlayTime(EngineMenuGameElapsedNs(), play_time, sizeof play_time);
    md3::CardBegin(kGameCardId);
    md3::SectionTitle("Game");
    DrawInfoRow(ENGINE_MENU_GAME_TITLE, info.title);
    DrawInfoRow(ENGINE_MENU_GAME_VERSION, info.version);
    DrawInfoRow(ENGINE_MENU_GAME_TITLE_ID, info.title_id);
    DrawInfoRow(ENGINE_MENU_GAME_CONTENT, info.content);
    DrawInfoRow(ENGINE_MENU_GAME_PLAY_TIME, play_time);
    DrawInfoRow(ENGINE_MENU_GAME_BUILD, info.build);
    md3::CardEnd();
}

void DrawPauseRow() {
    const md3::Theme& theme = md3::CurrentTheme();
    bool paused = EngineMenuGamePlayerPaused() != 0;
    md3::RowBegin("##pause", kPauseLabel, kPauseHelp, false, md3::kSwitchWidthPx * theme.scale,
                  md3::kSwitchHeightPx * theme.scale);
    if (md3::Switch("##pause", &paused)) EngineMenuGameAction(ENGINE_MENU_GAME_PAUSE);
    md3::RowEnd();
}

void DrawExitButton() {
    if (md3::Button("##exit_game", kExitLabel, md3::ButtonKind::ErrorOutlined)) md3::DialogOpen(kExitDialogId);
    const bool open = md3::DialogBegin(kExitDialogId, kExitHeader,
                                       kDialogWidthPx * md3::CurrentTheme().scale);
    if (open) {
        md3::BodyText(kExitBody);
        ImGui::Spacing();
        if (md3::Button("##exit_cancel", "Cancel", md3::ButtonKind::Text)) md3::DialogClose();
        // The dialog opens with the focus on Cancel, so a stray press does not exit.
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (md3::Button("##exit_confirm", "Exit", md3::ButtonKind::Filled)) {
            EngineMenuGameAction(ENGINE_MENU_GAME_EXIT);
            md3::DialogClose();
        }
    }
    md3::DialogEnd(open);
}

// The runtime's slots copied when it publishes a new list. 0 keeps the buffers; -1 is an error that the page says one
// time, and then it draws no slot.
void CopySlots() {
    const int count = EngineMenuStateSlotsCopy(g_slots, STATE_SLOTS_MAX, &g_slots_generation);
    if (count < 0) {
        g_slots_failed = true;
        LOG_LIMIT(kSlotsLogMax, "engine menu: the save state list could not be read\n");
        return;
    }
    g_slots_failed = false;
    if (count == 0) return;
    g_slot_count = count;
    for (int i = 0; i < count; ++i)
        if (g_slots[i].used) imgui_state_thumbs_dirty(i, g_slots[i].thumb);
    if (g_selected_slot >= count) g_selected_slot = count - 1;
    if (g_selected_slot < 0) g_selected_slot = 0;
}

// The second line of a slot's row: its date and play time, why it cannot load, or that it is empty.
const char* SlotDetail(const StateSlotCopy& slot) {
    if (!slot.used) return kSlotEmpty;
    return slot.why[0] != '\0' ? slot.why : slot.when;
}

void DrawSlotList() {
    const unsigned long long texture = imgui_state_thumbs_texture();
    const ImTextureRef thumbnail(static_cast<ImTextureID>(texture));
    char name[kSlotNameMax];
    char id[32];
    for (int i = 0; i < g_slot_count; ++i) {
        const StateSlotCopy& slot = g_slots[i];
        float u0, v0, u1, v1;
        EngineMenuGameSlotName(i, name, sizeof name);
        EngineMenuGameCellUv(i, &u0, &v0, &u1, &v1);
        std::snprintf(id, sizeof id, "##save_slot_%d", i);
        if (md3::StateSlotRow(id, name, SlotDetail(slot), slot.used != 0, slot.why[0] != '\0',
                              g_selected_slot == i, thumbnail, ImVec2(u0, v0), ImVec2(u1, v1)))
            g_selected_slot = i;
    }
}

// The buttons of the selected slot. The Auto slot has no Save: the runtime writes that slot before a load, never by hand.
void DrawSlotActions() {
    const int slot = g_selected_slot;
    const int actions = EngineMenuGameSlotActions(slot, &g_slots[slot], EngineMenuStateLoadSupported() != 0);
    if ((actions & ENGINE_MENU_SLOT_SAVE) != 0) {
        if (md3::Button("##slot_save", kSlotSaveLabel, md3::ButtonKind::Filled))
            EngineMenuStateRequest(STATE_SAVE, slot);
        ImGui::SameLine();
    }
    ImGui::BeginDisabled((actions & ENGINE_MENU_SLOT_LOAD) == 0);
    if (md3::Button("##slot_load", kSlotLoadLabel, md3::ButtonKind::Tonal)) g_slot_dialog = SlotDialog::Load;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled((actions & ENGINE_MENU_SLOT_DELETE) == 0);
    if (md3::Button("##slot_delete", kSlotDeleteLabel, md3::ButtonKind::ErrorOutlined))
        g_slot_dialog = SlotDialog::Delete;
    ImGui::EndDisabled();
}

void DrawLoadDialog() {
    char title[kSlotTitleMax];
    char body[kSlotBodyMax];
    EngineMenuGameLoadTitle(g_selected_slot, title, sizeof title);
    EngineMenuGameLoadBody(g_selected_slot, EngineMenuStateAutoBackup(), body, sizeof body);
    const bool open = md3::DialogBegin(kSlotLoadDialogId, title,
                                       kSlotDialogWidthPx * md3::CurrentTheme().scale);
    if (open) {
        md3::BodyText(body);
        ImGui::Spacing();
        if (md3::Button("##slot_load_cancel", kSlotCancelLabel, md3::ButtonKind::Text)) md3::DialogClose();
        // The dialog opens with the focus on Cancel, so a stray press does not load.
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (md3::Button("##slot_load_confirm", kSlotLoadLabel, md3::ButtonKind::Filled)) {
            EngineMenuStateRequest(STATE_LOAD, g_selected_slot);
            md3::DialogClose();
        }
    }
    md3::DialogEnd(open);
}

void DrawDeleteDialog() {
    char title[kSlotTitleMax];
    EngineMenuGameDeleteTitle(g_selected_slot, title, sizeof title);
    const bool open = md3::DialogBegin(kSlotDeleteDialogId, title,
                                       kSlotDialogWidthPx * md3::CurrentTheme().scale);
    if (open) {
        md3::BodyText(kSlotDeleteBody);
        ImGui::Spacing();
        if (md3::Button("##slot_delete_cancel", kSlotCancelLabel, md3::ButtonKind::Text)) md3::DialogClose();
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (md3::Button("##slot_delete_confirm", kSlotDeleteLabel, md3::ButtonKind::Filled)) {
            EngineMenuStateRequest(STATE_DELETE, g_selected_slot);
            md3::DialogClose();
        }
    }
    md3::DialogEnd(open);
}

// The confirm dialogs drawn at the page's level, as the mockup does.
void DrawSlotDialogs() {
    if (g_slot_dialog == SlotDialog::Load)
        md3::DialogOpen(kSlotLoadDialogId);
    else if (g_slot_dialog == SlotDialog::Delete)
        md3::DialogOpen(kSlotDeleteDialogId);
    g_slot_dialog = SlotDialog::None;
    DrawLoadDialog();
    DrawDeleteDialog();
}

// The "Slots" row. A new value of the setting asks the runtime a new slot list.
void DrawStateSlotsRow() {
    ImguiSettingRow row{};
    if (!imgui_settings_row_key(kStateSlotsKey, &row)) {
        LOG_LIMIT(kSlotsLogMax, "engine menu: the settings have no %s row\n", kStateSlotsKey);
        return;
    }
    if (row.ivalue != g_slots_setting) {
        g_slots_setting = row.ivalue;
        EngineMenuStateRefresh();
    }
    row.name = kStateSlotsLabel;
    row.help = kStateSlotsHelp;
    EngineMenuDrawDebugSettingRow(row);
}

void DrawAutoBackupRow() {
    ImguiSettingRow row{};
    if (!imgui_settings_row_key(kAutoBackupKey, &row)) {
        LOG_LIMIT(kSlotsLogMax, "engine menu: the settings have no %s row\n", kAutoBackupKey);
        return;
    }
    row.name = kAutoBackupLabel;
    row.help = kAutoBackupHelp;
    EngineMenuDrawDebugSettingRow(row);
}

void DrawSaveStatesCard() {
    md3::CardBegin(kSaveStatesCardId);
    md3::SectionTitle(kSaveStatesTitle);
    CopySlots();
    if (!g_slots_failed && g_slot_count > 0) {
        DrawSlotList();
        ImGui::Spacing();
        DrawSlotActions();
        ImGui::Spacing();
    }
    md3::BodyText(kHotkeyHint);
    ImGui::Spacing();
    DrawStateSlotsRow();
    DrawAutoBackupRow();
    md3::CardEnd();
    if (!g_slots_failed && g_slot_count > 0) DrawSlotDialogs();
}

// The Input card: the input_mode setting row, drawn with the settings model's own rule.
void DrawInputCard() {
    md3::CardBegin(kInputCardId);
    md3::SectionTitle(kInputTitle);
    ImguiSettingRow row{};
    if (imgui_settings_row_key(kInputModeKey, &row)) EngineMenuDrawSettingsRow(row);
    md3::CardEnd();
}

} // namespace

void EngineMenuDrawGamePage(void) {
    DrawGameCard();
    ImGui::Spacing();
    DrawSaveStatesCard();
    ImGui::Spacing();
    DrawPauseRow();
    ImGui::Spacing();
    DrawExitButton();
    ImGui::Spacing();
    DrawInputCard();
}

#endif // ENGINE_MENU_PURE_TEST
