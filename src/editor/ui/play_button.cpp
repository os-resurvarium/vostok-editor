// One button for Bake and play: ready, baking, in the game (Stop) or failed. A narrow toolbar shows a short state
// or the icon alone, with the full state in its tooltip.
#include "ui/ui.h"
#include "app/command_registry.h"
#include "app/editor.h"
#include "project/bake.h"
#include "ui/task_widgets.h"
#include "ui/panel_titles.h"

struct PlayButtonView {
    theme::ButtonState state = theme::BUTTON_IDLE;
    const char* icon = ICON_LC_PLAY;
    std::string text, shortText, tooltip;
    float fraction = -1;
    bool moving = false;
};

static PlayButtonView task_view(const Task& task) {
    PlayButtonView view;
    if (task.state == TaskState::Failed) {
        view.state = theme::BUTTON_FAILED;
        view.icon = ICON_LC_CIRCLE_X;
        view.text = std::string(task.kind == "play" ? "Play failed" : "Bake failed") + " \xC2\xB7 details";
        view.shortText = "Failed";
        view.tooltip = task.reason.empty() ? "Click for the details" : task.reason + "\n(click for the details)";
        return view;
    }
    if (task.kind == "bake") {
        float fraction = task_fraction(task);
        std::string percent = fraction >= 0 ? std::to_string((int)(fraction * 100)) + "%" : "";
        view.state = theme::BUTTON_WORKING;
        view.icon = ICON_LC_HAMMER;
        view.text = "Baking" + (percent.empty() ? "" : " " + percent) + " \xC2\xB7 " + task.stage;
        view.shortText = percent.empty() ? "Baking" : percent;
        view.tooltip = "Baking: " + task_stage_text(task) + "\nClick for the stages and Cancel";
        view.fraction = fraction;
        view.moving = fraction < 0;
        return view;
    }
    bool inGame = task.stage == "in the match";
    view.state = theme::BUTTON_STOP;
    view.icon = ICON_LC_SQUARE;
    view.text = "Stop \xC2\xB7 " + (inGame ? std::string("in game") : task.stage);
    view.shortText = inGame ? "In game" : "Starting";
    view.tooltip = inGame ? "In the game. Stop ends the game and the server this play test started"
                          : "Starting the game: " + task.stage + "\nStop ends the game and the server it started";
    view.moving = !inGame;  // starting: the band moves; in the game it rests
    return view;
}
static PlayButtonView current_view(const Editor& editor) {
    std::optional<Task> task = bake_or_play_task(editor);
    if (task && (task->state == TaskState::Running || task->state == TaskState::Failed))
        return task_view(*task);
    PlayButtonView view;
    bool play = play_available(editor.settings);
    view.icon = play ? ICON_LC_PLAY : ICON_LC_HAMMER;
    view.text = play ? "Bake and play" : "Bake";
    view.shortText = play ? "Play" : "Bake";
    view.tooltip = play ? "Saves, bakes into the test copy and starts it in a local match (F7: bake only)"
                        : "Saves and bakes into the test copy";
    return view;
}
static std::string form_label(const PlayButtonView& view, PlayForm form) {
    if (form == PlayForm::Icon)
        return view.icon;
    return std::string(view.icon) + "  " + (form == PlayForm::Full ? view.text : view.shortText);
}
// In font sizes; fixed, so the toolbar does not move as the state changes.
float play_button_width(PlayForm form) {
    static const float kWidthInFontSizes[kPlayFormCount] = {15, 7.5f, 2.5f};
    return roundf(ImGui::GetFontSize() * kWidthInFontSizes[(int)form]);
}

// A compact form's tooltip starts with the full state.
void ui_play_button(CommandContext& context, PlayForm form) {
    Editor& editor = context.editor;
    PlayButtonView view = current_view(editor);
    const CommandRegistry& registry = context.ui.commands;
    int command = find_command(registry, play_available(editor.settings) ? "file.play" : "file.bake");
    bool idle = view.state == theme::BUTTON_IDLE;
    ImGui::BeginDisabled(idle && (command < 0 || !command_enabled(registry, command, context)));
    std::string label = form_label(view, form) + "###play";  // the id stays while the label changes
    bool clicked = theme::task_button(label.c_str(), view.state, view.fraction, view.moving, play_button_width(form));
    ImGui::EndDisabled();
    std::string tooltip = form == PlayForm::Full ? view.tooltip : view.text + "\n" + view.tooltip;
    theme::item_tooltip(tooltip.c_str(), idle && command >= 0 ? chord_text(registry.keys[command]).c_str() : "");
    if (!clicked)
        return;
    if (idle)
        run_command(registry, command, context);
    else if (view.state == theme::BUTTON_STOP)
        stop_play_test(editor);
    else {
        show_window(context.ui.showBake, kBakeTitle);  // the stages and Cancel, or the failure's details
        context.ui.bakeSetup = false;
    }
}
