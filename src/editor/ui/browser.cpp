// Asset browser; the index, thumbnails and waveforms run within a time budget per frame.
#include "ui/browser.h"
#include "ui/panel_titles.h"
#include "app/editor.h"
#include "browser/model_info.h"
#include "browser/thumbnails.h"
#include "browser/user_data.h"
#include "core/settings.h"
#include "project/project.h"
#include "render/renderer.h"
#include "ui/task_widgets.h"
#include "ui/ui.h"

// Milliseconds per frame.
static const double kIndexBudgetMs = 2;
static const double kThumbBudgetMs = 4;
static const double kWaveBudgetMs = 3;
// Pixels at 100 %: theme::px scales them, as it scales the tiles.
static const float kSourcesWidth = 190;
static const float kSearchShare = 0.4f;  // share of the window's width: the chips follow on its row
static const float kDetailsWidth = 380;
static const float kSliderWidth = 160;
static const int kMaxDetailsPicture = 512;
static const float kJobBarWidth = 120;
static const float kJobBarHeight = 6;
// A details pane this many times wider than high (the docked strip) shows the picture beside the rest.
static const float kBesideRatio = 1.2f;

// work\ in the repository; in a package, the settings folder's.
static fs::path data_folder(Editor& editor) {
    return ws_data(editor.settings, editor.settings.workspaces[editor.settings.wsOpen]);
}
static fs::path user_file(Editor& editor) {
    return data_folder(editor) / "browser.tsv";
}
// Only the archives' map projects (the shipped maps, which the asset index lists), not the overlay's.
static void start_map_uses(Editor& editor) {
    editor.mapUses.start(editor.vfs.generation, editor.assets.maps, editor.vfs.archivePaths,
                         data_folder(editor) / "cache" / "map_uses.tsv");
}
static void step_index(Editor& editor, Renderer& renderer, BrowserUi& browser) {
    AssetIndex& index = editor.assets;
    if (index.stage == IX_START || index.vfsGeneration != editor.vfs.generation) {
        fs::path data = data_folder(editor);
        index.cacheFile = data / "cache" / "browser_index.tsv";
        renderer.thumbs.folder = data / "cache" / "thumbs";
        editor.waves.folder = data / "cache" / "waves";
        load_user(editor.browserUser, user_file(editor));
    }
    if (index_step(index, editor.vfs, deadline_in(kIndexBudgetMs)) &&
        !editor.mapUses.started_for(editor.vfs.generation))
        start_map_uses(editor);
    sync_prefab_assets(editor, renderer, browser.prefabs);
}
static void count_map_uses(Editor& editor, BrowserUi& browser) {
    const AssetIndex& index = editor.assets;
    std::string stamp = std::to_string(index.vfsGeneration) + "/" + std::to_string(index.stage >= IX_METADATA) + "/" +
                        browser.prefabs.assetsFor;
    if (editor.project.loaded)
        stamp += "/" + editor.project.name + "/" + std::to_string(editor.project.history.revision);
    if (stamp == browser.usesFor)
        return;
    auto started = std::chrono::steady_clock::now();
    browser.usesFor = stamp;
    if (editor.project.loaded && index.stage >= IX_METADATA)
        count_uses(editor.project.root, index, browser.uses);
    else
        for (int kind = 0; kind < A_KIND_COUNT; kind++)
            browser.uses[kind].assign(index.assets[kind].size(), 0);
    count_prefab_uses(editor, browser.uses[A_PREFAB]);
    browser.usesMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
}
static int uses_of(const BrowserUi& browser, int kind, int assetIndex) {
    const std::vector<int>& uses = browser.uses[kind];
    return assetIndex < (int)uses.size() ? uses[assetIndex] : 0;
}
static std::vector<BrowserChip> chips_of(const Editor& editor, int kind) {
    std::vector<BrowserChip> chips = browser_tab(kind).chips;
    for (const SavedSearch& search : editor.browserUser.searches)
        chips.push_back({search.name, search.query});
    return chips;
}
static std::string source_search(const BrowserUi& browser) {
    switch (browser.source) {
        case SRC_FAVORITES:
            return "fav:yes";
        case SRC_USED:
            return "used:yes";
        case SRC_COLLECTION:
            return "col:\"" + browser.sourceValue + "\"";
        case SRC_SHELF:
            return "k:\"" + browser.sourceValue + "\"";
        case SRC_FOLDER:
            return "in:\"" + browser.sourceValue + "\"";
        default:
            return "";
    }
}
static std::vector<SearchQuery> row_queries(const Editor& editor, const BrowserUi& browser) {
    std::vector<SearchQuery> queries{parse_search(browser.search), parse_search(source_search(browser))};
    for (const BrowserChip& chip : chips_of(editor, browser.tab))
        if (browser.chips.count(chip.name))
            queries.push_back(parse_search(chip.query));
    return queries;
}
static bool passes(const Editor& editor, const BrowserUi& browser, const std::vector<SearchQuery>& queries,
                   int assetIndex) {
    AssetFacts facts{uses_of(browser, browser.tab, assetIndex), &editor.browserUser, editor.vfs047.get(), &editor.vfs};
    for (const SearchQuery& query : queries)
        if (!search_matches(query, editor.assets.assets[browser.tab][assetIndex], facts))
            return false;
    return true;
}
// Recent keeps its own order (newest first); everything else the index's (by name).
static void update_rows(Editor& editor, BrowserUi& browser) {
    const AssetIndex& index = editor.assets;
    std::string stamp = std::to_string(browser.tab) + "|" + browser.search + "|" + std::to_string(browser.source) +
                        "|" + browser.sourceValue + "|" + browser.usesFor + "|" + std::to_string(index.stage) + "/" +
                        std::to_string(index.assets[browser.tab].size()) + "/" + std::to_string(index.metaKind) + "/" +
                        std::to_string(index.metaNext) + "|" + std::to_string(editor.browserUser.revision);
    for (const std::string& chip : browser.chips)
        stamp += "|" + chip;
    if (stamp == browser.rowsFor)
        return;
    browser.rowsFor = stamp;
    std::vector<SearchQuery> queries = row_queries(editor, browser);
    browser.searchError = queries[0].error;
    const std::vector<Asset>& assets = index.assets[browser.tab];
    auto keep = [&](int assetIndex) {
        if (passes(editor, browser, queries, assetIndex))
            browser.rows.push_back(assetIndex);
    };
    browser.rows.clear();
    if (browser.source == SRC_RECENT) {
        std::string prefix = std::string(asset_kind_word((AssetKind)browser.tab)) + ":";
        for (const std::string& key : editor.browserUser.recent) {
            auto found = key.compare(0, prefix.size(), prefix) == 0
                             ? index.byName[browser.tab].find(key.substr(prefix.size()))
                             : index.byName[browser.tab].end();
            if (found != index.byName[browser.tab].end())
                keep(found->second);
        }
    } else
        for (int assetIndex = 0; assetIndex < (int)assets.size(); assetIndex++)
            keep(assetIndex);
}

// Null when none, or when the index changed under it.
static const Asset* selected_asset(const Editor& editor, const BrowserUi& browser) {
    int selected = browser.selected[browser.tab];
    const std::vector<Asset>& assets = editor.assets.assets[browser.tab];
    return selected >= 0 && selected < (int)assets.size() ? &assets[selected] : nullptr;
}
// picked: by the user (a click, not a key); it also goes to the Recent list.
static void select_asset(Editor& editor, BrowserUi& browser, int assetIndex, bool picked) {
    browser.selected[browser.tab] = assetIndex;
    if (picked)
        note_recent(editor.browserUser,
                    asset_key((AssetKind)browser.tab, editor.assets.assets[browser.tab][assetIndex].name));
}
// The asset is selected and scrolled to once the index lists it (resolve_find).
void browser_find(BrowserUi& browser, AssetKind kind, const std::string& name) {
    show_window(browser.shown, kBrowserTitle);
    browser.findKind = kind;
    browser.findName = name;
}
static void resolve_find(Editor& editor, BrowserUi& browser) {
    if (browser.findName.empty() || editor.assets.stage < IX_METADATA)
        return;
    const Asset* asset = find_asset(editor.assets, browser.findKind, browser.findName);
    if (!asset) {
        editor.log.status = "not in the asset browser: " + browser.findName;
        browser.findName.clear();
        return;
    }
    int assetIndex = (int)(asset - editor.assets.assets[browser.findKind].data());
    browser.tab = browser.findKind;
    browser.tabsReady = false;
    bool recent = std::find(editor.browserUser.recent.begin(), editor.browserUser.recent.end(),
                            asset_key(asset->kind, asset->name)) != editor.browserUser.recent.end();
    if (!passes(editor, browser, row_queries(editor, browser), assetIndex) ||
        (browser.source == SRC_RECENT && !recent)) {
        browser.search.clear();
        browser.chips.clear();
        browser.source = SRC_ALL;
        browser.sourceValue.clear();
    }
    browser.selected[browser.tab] = assetIndex;
    browser.scrollToSelected = true;
    browser.findName.clear();
}
static void activate(Editor& editor, Renderer& renderer, const Asset& asset) {
    const BrowserTab& tab = browser_tab(asset.kind);
    if (tab.activate) {
        tab.activate(editor, renderer, asset);
        note_recent(editor.browserUser, asset_key(asset.kind, asset.name));
    }
}
static void browser_keys(Editor& editor, Renderer& renderer, BrowserUi& browser, int rowsOnScreen) {
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || ImGui::GetIO().WantTextInput ||
        browser.rows.empty())
        return;
    const Asset* selected = selected_asset(editor, browser);
    auto at = std::find(browser.rows.begin(), browser.rows.end(), browser.selected[browser.tab]);
    int position = at == browser.rows.end() ? -1 : (int)(at - browser.rows.begin());
    int columns = browser.tileSize <= kListTileSize ? 1 : browser.columns;
    int step = ImGui::IsKeyPressed(ImGuiKey_RightArrow)  ? 1
               : ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ? -1
               : ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? columns
               : ImGui::IsKeyPressed(ImGuiKey_UpArrow)   ? -columns
               : ImGui::IsKeyPressed(ImGuiKey_PageDown)  ? columns * rowsOnScreen
               : ImGui::IsKeyPressed(ImGuiKey_PageUp)    ? -columns * rowsOnScreen
                                                         : 0;
    if (step) {
        position = std::clamp(position < 0 ? 0 : position + step, 0, (int)browser.rows.size() - 1);
        select_asset(editor, browser, browser.rows[position], false);
        browser.scrollToSelected = true;
    }
    if (selected && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)))
        activate(editor, renderer, *selected);
}

static std::string info_line(const Asset& asset) {
    char text[96] = "";
    if (!asset.metaKnown)
        return "reading ...";
    if (asset.kind == A_MODEL)
        snprintf(text, sizeof text, "%d tris, %.1f x %.1f x %.1f m%s", asset.triangles, asset.extent[0],
                 asset.extent[1], asset.extent[2], asset.collision ? ", collision" : "");
    else if (asset.kind == A_TEXTURE)
        snprintf(text, sizeof text, "%d x %d %s", asset.width, asset.height, asset.format.c_str());
    else if (asset.kind == A_MATERIAL)
        snprintf(text, sizeof text, "%s, %d textures", asset.stage.c_str(), (int)asset.textures.size());
    else if (asset.kind == A_SOUND)
        snprintf(text, sizeof text, "%.2f s, %d ch, %s%s", asset.seconds, asset.channels, asset.shelf.c_str(),
                 asset.shelf == "collection" ? " (repeats)" : "");
    else if (asset.kind == A_PREFAB)
        return std::to_string(asset.objects) + " objects, " + asset.shelf;
    return std::string(text) + (text[0] ? ", " : "") + memory_text(asset.bytes) + (asset.overlay ? ", overlay" : "");
}
static const char* short_name(const std::string& name) {
    size_t slash = name.rfind('/');
    return name.c_str() + (slash == std::string::npos ? 0 : slash + 1);
}
// A word wider than the square shrinks to its first letter: it ran over the list view's names.
static void draw_icon(ImDrawList* drawList, ImVec2 low, ImVec2 high, int kind) {
    static const char* const kIconWords[A_KIND_COUNT] = {"MODEL", "FX", "TEX", "MAT", "SOUND", "PREFAB"};
    theme::Token colour = browser_tab(kind).colour;
    drawList->AddRectFilled(low, high, theme::col(colour, 0.25f), 4);
    const char* word = kIconWords[kind];
    const char* wordEnd = word + strlen(word);
    if (ImGui::CalcTextSize(word).x > high.x - low.x - 2)
        wordEnd = word + 1;
    ImVec2 textSize = ImGui::CalcTextSize(word, wordEnd);
    drawList->AddText({(low.x + high.x - textSize.x) / 2, (low.y + high.y - textSize.y) / 2}, theme::col(colour), word,
                      wordEnd);
}
// Keeps the name's end: it tells assets apart (ambient/campfire/campfire, ambient/campfire/fireplace).
static std::string fitted_name(const std::string& name, float width) {
    if (ImGui::CalcTextSize(name.c_str()).x <= width)
        return name;
    float dotsWidth = ImGui::CalcTextSize("...").x;
    size_t start = 0;
    while (start < name.size() && ImGui::CalcTextSize(name.c_str() + start).x + dotsWidth > width)
        start++;
    return "..." + name.substr(start);
}
static void draw_picture(Renderer& renderer, ImDrawList* drawList, ImVec2 low, ImVec2 high, const Asset& asset) {
    auto live = browser_tab(asset.kind).livePicture;
    ID3D11ShaderResourceView* thumb = live ? live(renderer, asset) : nullptr;
    if (!thumb)
        thumb = thumb_find(renderer.thumbs, asset);
    if (thumb)
        drawList->AddImage((ImTextureID)thumb, low, high);
    else
        draw_icon(drawList, low, high, asset.kind);
}
static void asset_tooltip(Renderer& renderer, const BrowserUi& browser, const Asset& asset, int uses) {
    if (!ImGui::BeginTooltip())
        return;
    float side = theme::px(std::min(2.f * browser.tileSize, (float)kMaxTileSize));
    ImVec2 low = ImGui::GetCursorScreenPos();
    draw_picture(renderer, ImGui::GetWindowDrawList(), low, {low.x + side, low.y + side}, asset);
    ImGui::Dummy({side, side});
    ImGui::TextUnformatted(asset.name.c_str());
    ImGui::TextDisabled("%s", info_line(asset).c_str());
    if (uses)
        ImGui::TextDisabled("used %d x in this map", uses);
    ImGui::EndTooltip();
}

static void asset_menu(Editor& editor, Renderer& renderer, BrowserUi& browser, const Asset& asset) {
    if (!ImGui::BeginPopupContextItem("asset"))
        return;
    BrowserUser& user = editor.browserUser;
    std::string key = asset_key(asset.kind, asset.name);
    if (browser_tab(asset.kind).menu) {
        browser_tab(asset.kind).menu(editor, renderer, browser, asset);
        ImGui::Separator();
    }
    if (ImGui::MenuItem("Favorite", nullptr, user.favorites.count(key) > 0))
        toggle_favorite(user, key);
    if (ImGui::BeginMenu("Collections", !user.collections.empty())) {
        for (auto& [name, members] : user.collections)
            if (ImGui::MenuItem(name.c_str(), nullptr, members.count(key) > 0)) {
                if (!members.erase(key))
                    members.insert(key);
                user_changed(user);
            }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Copy name"))
        ImGui::SetClipboardText(asset.name.c_str());
    if (ImGui::MenuItem("Copy file path"))
        ImGui::SetClipboardText(asset.file.c_str());
    ImGui::EndPopup();
}
static void drag_source(const Asset& asset) {
    const char* payload = browser_tab(asset.kind).dragPayload;
    if (!payload || !ImGui::BeginDragDropSource())
        return;
    ImGui::SetDragDropPayload(payload, asset.name.c_str(), asset.name.size() + 1);
    ImGui::TextUnformatted(asset.name.c_str());
    ImGui::TextDisabled(asset.kind == A_PARTICLE   ? "drop it in the 3D view (on an anomaly spot: its effect)"
                        : asset.kind == A_SOUND    ? "drop it in the 3D view (on an emitter: its sound)"
                        : asset.kind == A_MATERIAL ? "a decal material: drop it on a surface in the 3D view"
                                                   : "drop it in the 3D view (Alt: aligned to the surface)");
    ImGui::EndDragDropSource();
}
// Call right after drawing the item: it reads ImGui's last item.
static void item_input(Editor& editor, Renderer& renderer, BrowserUi& browser, int assetIndex, const Asset& asset) {
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right))
        select_asset(editor, browser, assetIndex, true);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        activate(editor, renderer, asset);
    drag_source(asset);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_NoSharedDelay))
        asset_tooltip(renderer, browser, asset, uses_of(browser, browser.tab, assetIndex));
    asset_menu(editor, renderer, browser, asset);
}
// at: its corner on the picture's edge; right: it grows to the left.
static void tile_badge(ImDrawList* drawList, ImVec2 at, bool right, const char* text, theme::Token colour) {
    ImVec2 size = ImGui::CalcTextSize(text);
    ImVec2 low{right ? at.x - size.x - 6 : at.x, at.y};
    ImVec2 high{low.x + size.x + 6, low.y + size.y + 2};
    drawList->AddRectFilled(low, high, theme::col(theme::BG_WELL, 0.85f), 2);
    drawList->AddText({low.x + 3, low.y + 1}, theme::col(colour), text);
}
static void draw_tile(Editor& editor, Renderer& renderer, BrowserUi& browser, int assetIndex) {
    const Asset& asset = editor.assets.assets[browser.tab][assetIndex];
    float side = theme::px((float)browser.tileSize), lineHeight = ImGui::GetTextLineHeight();
    ImGui::PushID(assetIndex);
    ImVec2 low = ImGui::GetCursorScreenPos(), high{low.x + side, low.y + side};
    ImGui::InvisibleButton("tile", {side, side + lineHeight});
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    bool selected = browser.selected[browser.tab] == assetIndex;
    bool hovered = ImGui::IsItemHovered();
    drawList->AddRectFilled(low, high, theme::col(theme::BG_WELL), 4);
    draw_picture(renderer, drawList, low, high, asset);
    drawList->AddRectFilled(low, {low.x + 3, high.y}, theme::col(browser_tab(asset.kind).colour), 4,
                            ImDrawFlags_RoundCornersLeft);
    if (selected)
        drawList->AddRect({low.x - 1, low.y - 1}, {high.x + 1, high.y + 1}, theme::col(theme::ACCENT), 4, 0, 2);
    else
        drawList->AddRect(low, high, theme::col(hovered ? theme::TEXT_3 : theme::LINE_EDGE), 4);
    if (editor.browserUser.favorites.count(asset_key(asset.kind, asset.name)))
        tile_badge(drawList, {low.x + 6, low.y + 4}, false, ICON_LC_STAR, theme::ACCENT);
    if (int uses = uses_of(browser, browser.tab, assetIndex)) {
        char text[16];
        snprintf(text, sizeof text, "%dx", uses);
        tile_badge(drawList, {high.x - 4, low.y + 4}, true, text, theme::OK);
    }
    if (asset.kind == A_MODEL && asset.metaKnown && asset.collision)
        tile_badge(drawList, {high.x - 4, high.y - lineHeight - 6}, true, ICON_LC_BOX, theme::KIND_MODELS);
    if (selected)
        drawList->AddRectFilled({low.x, high.y + 1}, {high.x, high.y + lineHeight + 1}, theme::col(theme::ACCENT_WASH),
                                2);
    ImVec4 clip{low.x, high.y, high.x, high.y + lineHeight + 1};
    drawList->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {low.x + 2, high.y + 1}, theme::col(theme::TEXT_1),
                      short_name(asset.name), nullptr, 0, &clip);
    item_input(editor, renderer, browser, assetIndex, asset);
    ImGui::PopID();
}
// Only the rows on screen are drawn.
static void draw_grid(Editor& editor, Renderer& renderer, BrowserUi& browser) {
    float spacing = ImGui::GetStyle().ItemSpacing.x;
    float cell = theme::px((float)browser.tileSize) + spacing;
    float rowHeight = theme::px((float)browser.tileSize) + ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
    browser.columns = std::max(1, (int)((ImGui::GetContentRegionAvail().x + spacing) / cell));
    int rowCount = ((int)browser.rows.size() + browser.columns - 1) / browser.columns;
    if (browser.scrollRequest >= 0) {
        ImGui::SetScrollY(browser.scrollRequest);
        browser.scrollRequest = -1;
    }
    // A jump can change the columns (the scroll bar appears), so the request stays until the tile is in view.
    if (browser.scrollToSelected) {
        auto at = std::find(browser.rows.begin(), browser.rows.end(), browser.selected[browser.tab]);
        float top = (float)((at - browser.rows.begin()) / browser.columns) * rowHeight;
        float view = ImGui::GetWindowHeight();
        float bottom = top + std::min(rowHeight, view);
        if (top < ImGui::GetScrollY())
            ImGui::SetScrollY(top);
        else if (bottom > ImGui::GetScrollY() + view)
            ImGui::SetScrollY(bottom - view);
        else
            browser.scrollToSelected = false;
    }
    ImGuiListClipper clipper;
    clipper.Begin(rowCount, rowHeight);
    while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
            for (int column = 0; column < browser.columns; column++) {
                size_t position = (size_t)row * browser.columns + column;
                if (position >= browser.rows.size())
                    break;
                if (column)
                    ImGui::SameLine();
                draw_tile(editor, renderer, browser, browser.rows[position]);
            }
}
static void draw_list(Editor& editor, Renderer& renderer, BrowserUi& browser) {
    float side = ImGui::GetTextLineHeightWithSpacing();
    auto strip = browser_tab(browser.tab).listStrip;
    if (!ImGui::BeginTable("list", strip ? 5 : 4,
                           ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("NAME", ImGuiTableColumnFlags_WidthStretch, 3);
    ImGui::TableSetupColumn("SHELF", ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn("INFO", ImGuiTableColumnFlags_WidthStretch, 2);
    if (strip)
        ImGui::TableSetupColumn("WAVEFORM", ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn("USES", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("USES  ").x);
    theme::table_headers();
    ImGuiListClipper clipper;
    clipper.Begin((int)browser.rows.size(), side);
    while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
            int assetIndex = browser.rows[row];
            const Asset& asset = editor.assets.assets[browser.tab][assetIndex];
            ImGui::TableNextRow(0, side);
            ImGui::TableNextColumn();
            ImGui::PushID(assetIndex);
            ImVec2 low = ImGui::GetCursorScreenPos();
            draw_picture(renderer, ImGui::GetWindowDrawList(), low, {low.x + side - 2, low.y + side - 2}, asset);
            ImGui::SetCursorScreenPos({low.x + side + 2, low.y});
            std::string shown = fitted_name(asset.name, ImGui::GetContentRegionAvail().x);
            ImGui::Selectable(shown.c_str(), browser.selected[browser.tab] == assetIndex,
                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick);
            item_input(editor, renderer, browser, assetIndex, asset);
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", asset.shelf.c_str());
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", info_line(asset).c_str());
            if (strip) {
                ImGui::TableNextColumn();
                ImVec2 stripLow = ImGui::GetCursorScreenPos();
                strip(editor, asset, stripLow, {stripLow.x + ImGui::GetContentRegionAvail().x, stripLow.y + side - 2});
            }
            ImGui::TableNextColumn();
            if (int uses = uses_of(browser, browser.tab, assetIndex))
                ImGui::Text("%d", uses);
        }
    if (browser.scrollToSelected) {
        auto at = std::find(browser.rows.begin(), browser.rows.end(), browser.selected[browser.tab]);
        ImGui::SetScrollY(std::max(0.f, (float)(at - browser.rows.begin()) * side - ImGui::GetWindowHeight() / 2));
        browser.scrollToSelected = false;
    }
    ImGui::EndTable();
}

static void source_item(BrowserUi& browser, const char* label, BrowserSource source, const std::string& value = "") {
    bool current = browser.source == source && browser.sourceValue == value;
    if (ImGui::Selectable(label, current)) {
        browser.source = source;
        browser.sourceValue = value;
    }
}
static void folder_tree(BrowserUi& browser, const AssetFolder& folder) {
    for (const AssetFolder& sub : folder.folders) {
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (sub.folders.empty())
            flags |= ImGuiTreeNodeFlags_Leaf;
        if (browser.source == SRC_FOLDER && browser.sourceValue == sub.path)
            flags |= ImGuiTreeNodeFlags_Selected;
        bool open = ImGui::TreeNodeEx(sub.path.c_str(), flags, "%s  (%d)", sub.name.c_str(), sub.count);
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            browser.source = SRC_FOLDER;
            browser.sourceValue = sub.path;
        }
        if (open) {
            folder_tree(browser, sub);
            ImGui::TreePop();
        }
    }
}
static void shelf_tree(Editor& editor, BrowserUi& browser) {
    std::map<std::string, std::map<std::string, int>> shelves;
    for (const Asset& asset : editor.assets.assets[browser.tab])
        shelves[asset.group][asset.shelf]++;
    for (auto& [group, kinds] : shelves) {
        if (!ImGui::TreeNode(group.c_str()))
            continue;
        for (auto& [kind, count] : kinds) {
            std::string label = (kind.empty() ? "(none)" : kind) + "  (" + std::to_string(count) + ")";
            source_item(browser, label.c_str(), SRC_SHELF, group + "/" + kind);
        }
        ImGui::TreePop();
    }
}
static void collection_tree(Editor& editor, BrowserUi& browser) {
    BrowserUser& user = editor.browserUser;
    for (auto it = user.collections.begin(); it != user.collections.end();) {
        std::string label = it->first + "  (" + std::to_string(it->second.size()) + ")##" + it->first;
        source_item(browser, label.c_str(), SRC_COLLECTION, it->first);
        bool erase = false;
        if (ImGui::BeginPopupContextItem()) {
            erase = ImGui::MenuItem("Delete collection");
            ImGui::EndPopup();
        }
        it = erase ? user.collections.erase(it) : std::next(it);
        if (erase)
            user_changed(user);
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##newcollection", "new collection", &browser.newCollection,
                                 ImGuiInputTextFlags_EnterReturnsTrue) &&
        !browser.newCollection.empty()) {
        user.collections[browser.newCollection];
        user_changed(user);
        browser.newCollection.clear();
    }
}
static void draw_sources(Editor& editor, BrowserUi& browser) {
    source_item(browser, "All", SRC_ALL);
    source_item(browser, "Favorites", SRC_FAVORITES);
    source_item(browser, "Recent", SRC_RECENT);
    source_item(browser, "Used in this map", SRC_USED);
    if (ImGui::TreeNode("Collections")) {
        collection_tree(editor, browser);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Kinds")) {
        shelf_tree(editor, browser);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Folders")) {
        folder_tree(browser, editor.assets.folders[browser.tab]);
        ImGui::TreePop();
    }
}

static void details_lists(Editor& editor, BrowserUi& browser, const std::string& key) {
    BrowserUser& user = editor.browserUser;
    ImGui::TextDisabled("collections:");
    for (auto& [name, members] : user.collections)
        if (members.count(key)) {
            ImGui::SameLine();
            if (ImGui::SmallButton((name + " x##col").c_str())) {
                members.erase(key);
                user_changed(user);
            }
        }
    if (ImGui::BeginCombo("##addcollection", "add to collection", ImGuiComboFlags_HeightLarge)) {
        for (auto& [name, members] : user.collections)
            if (!members.count(key) && ImGui::Selectable(name.c_str())) {
                members.insert(key);
                user_changed(user);
            }
        ImGui::EndCombo();
    }
    ImGui::TextDisabled("tags:");
    std::set<std::string>& tags = user.tags[key];
    for (auto it = tags.begin(); it != tags.end();) {
        ImGui::SameLine();
        bool remove = ImGui::SmallButton((*it + " x##tag").c_str());
        it = remove ? tags.erase(it) : std::next(it);
        if (remove)
            user_changed(user);
    }
    if (tags.empty())
        user.tags.erase(key);
    if (ImGui::InputTextWithHint("##tag", "add tag", &browser.newTag, ImGuiInputTextFlags_EnterReturnsTrue) &&
        !browser.newTag.empty()) {
        user.tags[key].insert(browser.newTag);
        user_changed(user);
        browser.newTag.clear();
    }
}
static void details_about(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset) {
    BrowserUi& browser = ui.browser;
    ImGui::TextWrapped("%s", asset.name.c_str());
    ImGui::TextDisabled("%s", info_line(asset).c_str());
    if (ImGui::SmallButton("Copy name"))
        ImGui::SetClipboardText(asset.name.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy file path"))
        ImGui::SetClipboardText(asset.file.c_str());
    int uses = uses_of(browser, browser.tab, browser.selected[browser.tab]);
    if (uses)
        ImGui::TextDisabled("used %d x in this map", uses);
    else
        ImGui::TextDisabled("not used in this map");
    std::string key = asset_key(asset.kind, asset.name);
    bool favorite = editor.browserUser.favorites.count(key) > 0;
    if (ImGui::Checkbox("Favorite", &favorite))
        toggle_favorite(editor.browserUser, key);
    details_lists(editor, browser, key);
    if (browser_tab(asset.kind).details) {
        ImGui::Separator();
        browser_tab(asset.kind).details(editor, renderer, ui, asset);
    }
}
static void details_picture(Editor& editor, Renderer& renderer, UiState& ui, const Asset& asset, float side) {
    if (browser_tab(asset.kind).preview) {
        browser_tab(asset.kind).preview(editor, renderer, ui, asset, side);
        return;
    }
    side = std::min(side, theme::px((float)kMaxTileSize));
    ImVec2 low = ImGui::GetCursorScreenPos();
    draw_picture(renderer, ImGui::GetWindowDrawList(), low, {low.x + side, low.y + side}, asset);
    ImGui::Dummy({side, side});
}
static void draw_details(Editor& editor, Renderer& renderer, UiState& ui) {
    const Asset* asset = selected_asset(editor, ui.browser);
    if (!asset) {
        ImGui::TextDisabled("Select an asset to see it here.");
        return;
    }
    ImVec2 room = ImGui::GetContentRegionAvail();
    bool beside = room.x > room.y * kBesideRatio;
    float side = std::min(beside ? std::min(room.y, room.x / 2) : room.x, theme::px((float)kMaxDetailsPicture));
    if (beside)
        ImGui::BeginChild("picture", {side + ImGui::GetStyle().ScrollbarSize, 0});
    details_picture(editor, renderer, ui, *asset, side);
    if (beside) {
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("about");
    }
    details_about(editor, renderer, ui, *asset);
    if (beside)
        ImGui::EndChild();
}

// Draws over the last tab item: its label begins with spaces for the dot.
static void tab_dot(int kind) {
    ImVec2 low = ImGui::GetItemRectMin();
    float radius = ImGui::GetFontSize() * 0.22f;
    ImVec2 centre{low.x + ImGui::GetStyle().FramePadding.x + radius, (low.y + ImGui::GetItemRectMax().y) / 2};
    ImGui::GetWindowDrawList()->AddCircleFilled(centre, radius, theme::col(browser_tab(kind).colour));
}
static void draw_tabs(Editor& editor, BrowserUi& browser) {
    if (!ImGui::BeginTabBar("kinds"))
        return;
    bool shownByBar = false;
    for (int kind = 0; kind < A_KIND_COUNT; kind++) {
        char label[64];
        snprintf(label, sizeof label, "    %s  %d###%s", browser_tab(kind).label,
                 (int)editor.assets.assets[kind].size(), browser_tab(kind).label);
        // The bar shows a tab it is told to select only a frame later; until then the state keeps its tab.
        ImGuiTabItemFlags flags = !browser.tabsReady && kind == browser.tab ? ImGuiTabItemFlags_SetSelected : 0;
        bool open = ImGui::BeginTabItem(label, nullptr, flags);
        tab_dot(kind);
        if (open) {
            if (browser.tabsReady)
                browser.tab = kind;
            shownByBar = kind == browser.tab;
            ImGui::EndTabItem();
        }
    }
    browser.tabsReady |= shownByBar;
    ImGui::EndTabBar();
}
static void draw_chips(Editor& editor, BrowserUi& browser) {
    std::vector<BrowserChip> chips = chips_of(editor, browser.tab);
    size_t ownChips = browser_tab(browser.tab).chips.size();
    for (size_t chipIndex = 0; chipIndex < chips.size(); chipIndex++) {
        const BrowserChip& chip = chips[chipIndex];
        bool on = browser.chips.count(chip.name) > 0;
        if (theme::chip(chip.name.c_str(), on) && !browser.chips.erase(chip.name))
            browser.chips.insert(chip.name);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", chip.query.c_str());
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("Only this"))
                browser.chips = {chip.name};
            if (chipIndex >= ownChips && ImGui::MenuItem("Remove")) {
                auto& searches = editor.browserUser.searches;
                searches.erase(searches.begin() + (chipIndex - ownChips));
                browser.chips.erase(chip.name);
                user_changed(editor.browserUser);
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
    }
    if (theme::chip("+", false))
        ImGui::OpenPopup("savechip");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("Save the search as a chip");
    if (ImGui::BeginPopup("savechip")) {
        ImGui::TextDisabled("search: %s", browser.search.c_str());
        if (ImGui::InputTextWithHint("##chipname", "chip name", &browser.newChip,
                                     ImGuiInputTextFlags_EnterReturnsTrue) &&
            !browser.newChip.empty() && !browser.search.empty()) {
            editor.browserUser.searches.push_back({browser.newChip, browser.search});
            user_changed(editor.browserUser);
            browser.newChip.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    float sliderWidth = theme::px(kSliderWidth);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - sliderWidth));
    ImGui::SetNextItemWidth(sliderWidth);
    ImGui::SliderInt("##tile", &browser.tileSize, kListTileSize, kMaxTileSize,
                     browser.tileSize <= kListTileSize ? "list" : "tiles %d px");
}
// The bar moves from the job's first frame, before any count is known.
static void draw_job_bar(const Editor& editor) {
    for (const char* kind : {"index", "map uses", "thumbnails", "waveforms"}) {
        std::optional<Task> task = task_latest(editor.tasks, kind);
        if (!task || task->state != TaskState::Running)
            continue;
        ImGui::SameLine();
        ImVec2 at = ImGui::GetCursorScreenPos();
        float line = ImGui::GetTextLineHeight();
        float barWidth = theme::px(kJobBarWidth), barHeight = theme::px(kJobBarHeight);
        ImGui::SetCursorScreenPos({at.x, at.y + (line - barHeight) / 2});
        theme::progress_bar(task_fraction(*task), {barWidth, barHeight});
        ImGui::SetCursorScreenPos({at.x + barWidth + ImGui::GetStyle().ItemSpacing.x, at.y});
        ImGui::TextDisabled("%s", task_stage_text(*task).c_str());
        return;
    }
}
static void draw_status(Editor& editor, BrowserUi& browser) {
    const AssetIndex& index = editor.assets;
    ImGui::TextDisabled("%d of %d", (int)browser.rows.size(), (int)index.assets[browser.tab].size());
    draw_job_bar(editor);
    if (browser.tab == A_PREFAB && !editor.prefabs.report.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("|  %s", editor.prefabs.report.c_str());
    }
    if (!browser.searchError.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(theme::vec(theme::ERROR_TEXT), "|  %s", browser.searchError.c_str());
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Refresh"))
        index_restart(editor.assets);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
        ImGui::SetTooltip("List the game's and the overlay's files again (after an import)");
}

// The headless pictures wait for this.
bool browser_settled(const Editor& editor, const Renderer& renderer, const BrowserUi& browser) {
    bool modelShown = browser.tab == A_MODEL && browser.selected[A_MODEL] >= 0;
    bool modelDone = renderer.preview.loaded && browser.models.info.done;
    bool textureShown = browser.tab == A_TEXTURE && browser.selected[A_TEXTURE] >= 0;
    bool textureDone = renderer.texturePreview.loaded || renderer.texturePreview.failed;
    return editor.assets.stage == IX_DONE && renderer.thumbs.waiting == 0 && editor.waves.waiting == 0 &&
           editor.mapUses.ready() && (!modelShown || modelDone) && (!textureShown || textureDone);
}
static void follow_tab_tile_size(BrowserUi& browser) {
    if (browser.tileTab == browser.tab)
        return;
    browser.tileSizes[browser.tileTab] = browser.tileSize;
    browser.tileSize = browser.tileSizes[browser.tab];
    browser.tileTab = browser.tab;
}

float browser_strip_height() {
    const ImGuiStyle& style = ImGui::GetStyle();
    float tileRow = theme::px((float)kStartTileSize) + ImGui::GetTextLineHeight() + style.ItemSpacing.y;
    return ImGui::GetFrameHeight() + 2 * style.WindowPadding.y + 3 * ImGui::GetFrameHeightWithSpacing() + tileRow +
           2 * style.CellPadding.y + style.ItemSpacing.y;
}

void ui_browser(Editor& editor, Renderer& renderer, UiState& ui) {
    BrowserUi& browser = ui.browser;
    if (!browser.shown || editor.settings.wsOpen < 0)
        return;
    ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({display.x * 0.15f, display.y * 0.42f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({display.x * 0.7f, display.y * 0.54f}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(kBrowserTitle, &browser.shown)) {
        step_index(editor, renderer, browser);
        resolve_find(editor, browser);
        count_map_uses(editor, browser);
        draw_tabs(editor, browser);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * kSearchShare);
        ImGui::InputTextWithHint("##search", "search: words, !not, \"phrase\", wild*card, t:model k:props tri<5000 ...",
                                 &browser.search);
        ImGui::SameLine();
        follow_tab_tile_size(browser);
        draw_chips(editor, browser);
        update_rows(editor, browser);
        // A child of height 0 would reach the window's bottom and push the status line out of view.
        float statusHeight = ImGui::GetFrameHeightWithSpacing();
        float paneHeight = ImGui::GetContentRegionAvail().y - statusHeight - 2 * ImGui::GetStyle().CellPadding.y;
        if (ImGui::BeginTable("layout", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                              {0, -statusHeight})) {
            ImGui::TableSetupColumn("sources", ImGuiTableColumnFlags_WidthFixed, theme::px(kSourcesWidth));
            ImGui::TableSetupColumn("assets", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("details", ImGuiTableColumnFlags_WidthFixed, theme::px(kDetailsWidth));
            ImGui::TableNextColumn();
            ImGui::BeginChild("sources", {0, paneHeight});
            draw_sources(editor, browser);
            ImGui::EndChild();
            ImGui::TableNextColumn();
            ImGui::BeginChild("assets", {0, paneHeight});
            if (browser.tileSize <= kListTileSize)
                draw_list(editor, renderer, browser);
            else
                draw_grid(editor, renderer, browser);
            int rowsOnScreen = std::max(1, (int)(ImGui::GetWindowHeight() / theme::px(browser.tileSize + 20.f)));
            browser_keys(editor, renderer, browser, rowsOnScreen);
            ImGui::EndChild();
            ImGui::TableNextColumn();
            ImGui::BeginChild("details", {0, paneHeight});
            draw_details(editor, renderer, ui);
            ImGui::EndChild();
            ImGui::EndTable();
        }
        draw_status(editor, browser);
    }
    ImGui::End();
    thumb_work(editor.vfs, editor.log, renderer, deadline_in(kThumbBudgetMs));
    wave_work(editor.waves, editor.vfs, deadline_in(kWaveBudgetMs));
    if (editor.browserUser.dirty && !editor.settings.headless) {
        std::string text = user_text(editor.browserUser);
        renderer.thumbs.writer.write(user_file(editor), std::vector<uint8_t>(text.begin(), text.end()));
        editor.browserUser.dirty = false;
    }
}
