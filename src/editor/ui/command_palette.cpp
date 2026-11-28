#include "ui/command_palette.h"
#include "app/command_registry.h"
#include "app/editor.h"
#include "browser/search.h"
#include "core/fuzzy.h"
#include "core/settings.h"
#include "project/project.h"
#include "tools/edit_tools.h"
#include "tools/viewport.h"
#include "ui/ui.h"
#include "ui/panel_titles.h"

// kRecentPoints per place in the recent picks (the newest gets the most); kCommandPoints lifts a command or setting
// over an asset or object of the same score.
static const int kRecentPoints = 60;
static const int kCommandPoints = 10;
static const size_t kRecentPicks = 20;
static const size_t kShownResults = 200;

// Filter terms (key:value, comparisons, !not, "phrases") go to the browser's search parser.
struct PaletteQuery {
    std::string words, filters;
};
static PaletteQuery split_query(const std::string& query) {
    PaletteQuery split;
    size_t at = 0;
    while (at < query.size()) {
        if (query[at] == ' ') {
            at++;
            continue;
        }
        size_t end = query[at] == '"' ? query.find('"', at + 1) : query.find(' ', at);
        end = end == std::string::npos ? query.size() : end + (query[at] == '"' ? 1 : 0);
        std::string token = query.substr(at, end - at);
        bool filter = token[0] == '!' || token[0] == '"' || token.find_first_of(":<>=") != std::string::npos;
        (filter ? split.filters : split.words) += token + " ";
        at = end;
    }
    return split;
}
// Only the shown matches become entries: an entry for each of 50 000 matches took most of a search.
// index: a command's, an asset's (with its kind) or an object's in Project::inst.
struct Match {
    int score = 0;
    PaletteKind kind = PK_COMMAND;
    int first = 0, second = 0;
};
struct RecentPoints {
    std::map<int, int> commands;
    std::map<std::pair<int, int>, int> assets;
};
static RecentPoints recent_points(const Editor& editor, const CommandRegistry& registry) {
    RecentPoints points;
    const std::vector<std::string>& recent = editor.settings.recentPicks;
    for (size_t place = 0; place < recent.size(); place++) {
        int value = kRecentPoints - (int)place;
        const std::string& key = recent[place];
        if (key.rfind("command:", 0) == 0 && find_command(registry, key.substr(8)) >= 0)
            points.commands[find_command(registry, key.substr(8))] = value;
        for (int kind = 0; kind < A_KIND_COUNT && key.rfind("asset:", 0) == 0; kind++) {
            std::string prefix = std::string("asset:") + asset_kind_word((AssetKind)kind) + ":";
            if (key.rfind(prefix, 0) != 0)
                continue;
            auto found = editor.assets.byName[kind].find(key.substr(prefix.size()));
            if (found != editor.assets.byName[kind].end())
                points.assets[{kind, found->second}] = value;
        }
    }
    return points;
}

static void match_commands(const CommandRegistry& registry, const std::string& words, const RecentPoints& recent,
                           std::vector<Match>& matches) {
    for (int index = 0; index < (int)registry.commands.size(); index++) {
        const CommandSpec& spec = registry.commands[index];
        int score = std::max(fuzzy_score(words, spec.name), fuzzy_score(words, spec.group + " " + spec.name));
        if (score == kNoMatch)
            continue;
        auto bonus = recent.commands.find(index);
        score += kCommandPoints + (bonus == recent.commands.end() ? 0 : bonus->second);
        matches.push_back({score, spec.checked ? PK_SETTING : PK_COMMAND, index, 0});
    }
}
static void match_assets(Editor& editor, const PaletteQuery& query, const RecentPoints& recent,
                         std::vector<Match>& matches) {
    SearchQuery filters = parse_search(query.filters);
    AssetFacts facts{0, &editor.browserUser, editor.vfs047.get(), &editor.vfs};
    for (int kind = 0; kind < A_KIND_COUNT; kind++) {
        const std::vector<Asset>& assets = editor.assets.assets[kind];
        for (int index = 0; index < (int)assets.size(); index++) {
            int score = fuzzy_score(query.words, assets[index].name);
            if (score == kNoMatch || (!filters.groups.empty() && !search_matches(filters, assets[index], facts)))
                continue;
            auto bonus = recent.assets.find({kind, index});
            matches.push_back({score + (bonus == recent.assets.end() ? 0 : bonus->second), PK_ASSET, kind, index});
        }
    }
}
static const std::string& object_name(const Inst& inst) {
    return inst.label.empty() ? inst.type : inst.label;
}
static void match_objects(Editor& editor, const PaletteQuery& query, std::vector<Match>& matches) {
    OutlinerFilter filter;
    filter.query = parse_search(query.filters);
    for (int index = 0; index < (int)editor.project.inst.size(); index++) {
        const Inst& inst = editor.project.inst[index];
        int score = fuzzy_score(query.words, object_name(inst));
        if (score != kNoMatch && outliner_matches(filter, inst))
            matches.push_back({score, PK_OBJECT, index, 0});
    }
}
// Also the sort key on equal scores.
static const std::string& match_name(const Editor& editor, const UiState& ui, const Match& match) {
    if (match.kind == PK_ASSET)
        return editor.assets.assets[match.first][match.second].name;
    if (match.kind == PK_OBJECT)
        return object_name(editor.project.inst[match.first]);
    return ui.commands.commands[match.first].name;
}
// The command's own reason, else the usual one, in the order a user meets them.
static std::string disabled_reason(CommandContext& context, const CommandSpec& spec) {
    const Editor& editor = context.editor;
    if (spec.whyDisabled)
        return spec.whyDisabled;
    if (editor.settings.wsOpen < 0)
        return "open a game folder first";
    if (!editor.project.loaded)
        return "open a map first";
    if (editor.jobs.running)
        return "wait until the running tool has finished";
    if (!editor.sel.valid())
        return "select an object first";
    return "not available right now";
}
static PaletteItem make_item(CommandContext& context, const Match& match) {
    PaletteItem item;
    item.kind = match.kind;
    item.score = match.score;
    item.label = match_name(context.editor, context.ui, match);
    if (match.kind == PK_ASSET) {
        item.detail = asset_kind_word((AssetKind)match.first);
        item.key = "asset:" + item.detail + ":" + item.label;
        item.assetKind = (AssetKind)match.first;
        item.asset = match.second;
    } else if (match.kind == PK_OBJECT) {
        const Inst& inst = context.editor.project.inst[match.first];
        item.detail = std::string(kListName[inst.list]) + " #" + std::to_string(inst.index);
        item.object = {inst.list, inst.index};
    } else {
        const CommandRegistry& registry = context.ui.commands;
        item.detail = registry.commands[match.first].group;
        if (match.kind == PK_SETTING)
            item.detail += command_checked(registry, match.first, context) ? "  [on]" : "  [off]";
        if (registry.keys[match.first])
            item.detail += "  " + chord_text(registry.keys[match.first]);
        item.key = "command:" + registry.commands[match.first].id;
        item.command = match.first;
        if (!command_enabled(registry, match.first, context))
            item.disabled = disabled_reason(context, registry.commands[match.first]);
    }
    return item;
}
// For an empty text: the recent picks, then the commands in menu order.
std::vector<PaletteItem> palette_results(Editor& editor, Renderer& renderer, UiState& ui, const std::string& query,
                                         size_t limit) {
    CommandContext context{editor, renderer, ui};
    PaletteQuery split = split_query(query);
    RecentPoints recent = recent_points(editor, ui.commands);
    std::vector<Match> matches;
    bool typed = !split.words.empty() || !split.filters.empty();
    if (split.filters.empty())  // filter terms are about assets and objects
        match_commands(ui.commands, split.words, recent, matches);
    if (typed) {
        match_assets(editor, split, recent, matches);
        match_objects(editor, split, matches);
    }
    size_t shown = std::min(limit, matches.size());
    if (!typed)  // keep the menu order below the recent picks
        std::stable_sort(matches.begin(), matches.end(),
                         [](const Match& first, const Match& second) { return first.score > second.score; });
    else
        std::partial_sort(matches.begin(), matches.begin() + (std::ptrdiff_t)shown, matches.end(),
                          [&](const Match& first, const Match& second) {
                              return first.score != second.score
                                         ? first.score > second.score
                                         : match_name(editor, ui, first) < match_name(editor, ui, second);
                          });
    std::vector<PaletteItem> items;
    for (size_t index = 0; index < shown; index++)
        items.push_back(make_item(context, matches[index]));
    return items;
}

void palette_pick(Editor& editor, Renderer& renderer, UiState& ui, const PaletteItem& item) {
    if (!item.key.empty()) {
        push_recent(editor.settings.recentPicks, item.key, kRecentPicks);
        if (!editor.settings.headless)
            save_settings(editor.settings);
    }
    CommandContext context{editor, renderer, ui};
    if (item.kind == PK_COMMAND || item.kind == PK_SETTING)
        run_command(ui.commands, item.command, context);
    else if (item.kind == PK_ASSET && item.asset < (int)editor.assets.assets[item.assetKind].size()) {
        const Asset& asset = editor.assets.assets[item.assetKind][item.asset];
        browser_find(ui.browser, item.assetKind, asset.name);
        if (auto activate = browser_tab(item.assetKind).activate)
            activate(editor, renderer, asset);
    } else if (item.kind == PK_OBJECT && obj(editor.project, item.object.list, item.object.index)) {
        select_only(editor, item.object);
        frame_selection(editor, renderer);
    }
}
void open_palette(UiState& ui) {
    ui.palette.open = true;
    ui.palette.focus = true;
    ui.palette.query.clear();
    ui.palette.resultsFor = "\x01";  // never typed: the results are found again
    ui.palette.selected = 0;
}

// After the query box: the box itself takes Enter and Escape and lets go of the keyboard in that frame, so those count
// when it was just deactivated too. True on Enter.
static bool palette_keys(PaletteUi& palette) {
    bool active = ImGui::IsItemActive();
    if (!active && !ImGui::IsItemDeactivated())
        return false;
    int count = (int)palette.results.size();
    if (active && ImGui::IsKeyPressed(ImGuiKey_DownArrow))
        palette.selected = std::min(palette.selected + 1, count - 1);
    if (active && ImGui::IsKeyPressed(ImGuiKey_UpArrow))
        palette.selected = std::max(palette.selected - 1, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        palette.open = false;
    return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
}
// Fixed width (the widest kind's), so the names line up.
static void kind_label(const char* word) {
    float width = ImGui::CalcTextSize("setting").x + 10;
    ImVec2 low = ImGui::GetCursorScreenPos();
    float height = ImGui::GetTextLineHeight();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(low, {low.x + width, low.y + height}, theme::col(theme::BG_WELL, 0.6f), 3);
    drawList->AddText({low.x + 5, low.y}, theme::col(theme::TEXT_2), word);
    ImGui::Dummy({width, height});
}
static void marked_name(const std::string& name, const std::string& query) {
    bool marks[256] = {};
    std::string_view shown(name.data(), std::min(name.size(), sizeof marks));
    fuzzy_marks(query, shown, marks);
    size_t start = 0;
    while (start < shown.size()) {
        size_t end = start;
        while (end < shown.size() && marks[end] == marks[start])
            end++;
        if (start > 0)
            ImGui::SameLine(0, 0);  // the runs side by side
        ImGui::PushStyleColor(ImGuiCol_Text, theme::vec(marks[start] ? theme::ACCENT : theme::TEXT_1));
        ImGui::TextUnformatted(shown.data() + start, shown.data() + end);
        ImGui::PopStyleColor();
        start = end;
    }
}
// Returns the picked index (-1: none).
static int palette_list(PaletteUi& palette, bool scrollToSelected) {
    static const char* const kKindWords[] = {"command", "setting", "asset", "object"};
    int picked = -1;
    ImGuiListClipper clipper;
    clipper.Begin((int)palette.results.size());
    if (scrollToSelected)
        clipper.IncludeItemByIndex(palette.selected);
    while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
            const PaletteItem& item = palette.results[row];
            bool disabled = !item.disabled.empty();
            ImGui::PushID(row);
            if (ImGui::Selectable("##row", row == palette.selected, ImGuiSelectableFlags_AllowOverlap) && !disabled)
                picked = row;
            if (scrollToSelected && row == palette.selected)
                ImGui::SetScrollHereY();
            ImGui::BeginDisabled(disabled);  // greyed, with the reason in place of the details
            ImGui::SameLine(0, 0);
            kind_label(kKindWords[item.kind]);
            ImGui::SameLine();
            marked_name(item.label, palette.resultsFor);
            ImGui::SameLine();
            ImGui::TextDisabled("%s", disabled ? ("(" + item.disabled + ")").c_str() : item.detail.c_str());
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    return picked;
}
void ui_command_palette(Editor& editor, Renderer& renderer, UiState& ui) {
    PaletteUi& palette = ui.palette;
    if (!palette.open)
        return;
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x / 2, viewport->WorkPos.y + 40},
                            ImGuiCond_Always, {0.5f, 0});
    ImGui::SetNextWindowSize({std::min(theme::px(720), viewport->WorkSize.x - 40), theme::px(420)}, ImGuiCond_Always);
    bool justOpened = palette.focus;
    palette.focus = false;
    if (justOpened)
        ImGui::SetNextWindowFocus();
    if (ImGui::Begin(kPaletteTitle, &palette.open,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking)) {
        if (justOpened)
            ImGui::SetKeyboardFocusHere();
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                 !ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows))
            palette.open = false;  // a click elsewhere closes it
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##query", "commands, settings, assets, objects (t:model, tri<5000 ...)",
                                 &palette.query);
        int selectedBefore = palette.selected;
        bool enter = palette_keys(palette);
        if (palette.query != palette.resultsFor) {
            auto started = std::chrono::steady_clock::now();
            palette.results = palette_results(editor, renderer, ui, palette.query, kShownResults);
            palette.searchMs =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            palette.resultsFor = palette.query;
            palette.selected = 0;
        }
        ImGui::BeginChild("results", {0, -ImGui::GetTextLineHeightWithSpacing()});
        int picked = palette_list(palette, palette.selected != selectedBefore);
        ImGui::EndChild();
        ImGui::TextDisabled("%d found  |  Up / Down choose, Enter runs, Esc closes", (int)palette.results.size());
        ImGui::SetItemTooltip("searched in %.1f ms", palette.searchMs);
        if (enter && !palette.results.empty() && palette.results[palette.selected].disabled.empty())
            picked = palette.selected;
        else if (enter)
            palette.focus = true;  // a command that cannot run: nothing happens, the box keeps the keyboard
        if (picked >= 0) {
            PaletteItem item = palette.results[picked];
            palette.open = false;
            palette_pick(editor, renderer, ui, item);
        }
    }
    ImGui::End();
}
