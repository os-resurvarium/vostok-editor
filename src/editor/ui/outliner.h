// The tree is flat rows, so a clipper draws only the rows on screen.
#pragma once
#include "core/common.h"
#include "browser/search.h"
#include "project/selection.h"

struct Inst;
struct Project;

enum ObjectKind {
    OK_VISUAL,
    OK_CLIENT,
    OK_SOUND,
    OK_LIGHT,
    OK_ANOMALY,
    OK_SPAWN,
    OK_ZONE,
    OK_COLLISION,
    OK_COUNT
};
extern const char* const kObjectKindWord[OK_COUNT];

// A header's objects are OutlinerTree::order[first, first + count), also while it is closed.
struct OutlinerRow {
    enum Type {
        LIST,
        LAYER,
        GROUP,
        OBJECT
    };
    Type type = OBJECT;
    int depth = 0;
    int list = 0;
    std::string name;  // a layer's or a group's name
    std::string key;   // a header's key in OutlinerUi::open
    int inst = -1;     // an object's index in Project::inst
    int first = 0, count = 0;
    long long triangles = 0;
};

// order: the matching objects (Project::inst indices) in tree order.
struct OutlinerTree {
    std::vector<OutlinerRow> rows;
    std::vector<int> order;
};

// kinds: a bit per ObjectKind (none: every kind). inView: inside viewProj, not hidden, markers near enough to draw.
struct OutlinerFilter {
    SearchQuery query;
    unsigned kinds = 0;
    bool inView = false;
    XMFLOAT4X4 viewProj{};
    XMFLOAT3 camPos{};
};

// openRevision counts the changes of open; a change of the primary selection made elsewhere scrolls to it.
// nameAction: an OutlinerName.
struct OutlinerUi {
    std::string search;
    unsigned kinds = 0;
    bool inView = false;
    std::set<std::string> open;
    unsigned openRevision = 0;
    OutlinerTree tree;
    std::string builtSearch;
    unsigned builtKinds = 0, builtInstRevision = 0, builtOpenRevision = 0;
    bool built = false, builtInView = false;
    XMFLOAT4X4 builtView{};
    Sel shownSel;
    bool clicked = false, scrollToSel = false;
    int nameAction = 0;
    bool nameRequested = false;
    std::string nameTarget;
    char name[96] = "";
};

ObjectKind object_kind(const Inst& inst);
long long object_triangles(const Inst& inst);
bool box_in_view(const XMFLOAT4X4& viewProj, XMFLOAT3 boxMin, XMFLOAT3 boxMax);
bool outliner_matches(const OutlinerFilter& filter, const Inst& inst);
std::string outliner_key(int list, const std::string& layer = "", const std::string& group = "");
OutlinerTree build_outliner_tree(const Project& project, const OutlinerFilter& filter,
                                 const std::set<std::string>& open);
