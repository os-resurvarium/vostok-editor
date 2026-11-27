#include "project/align.h"
#include "app/commands.h"
#include "app/editor.h"
#include "project/edits.h"
#include "project/project.h"
#include "tools/edit_tools.h"

static const char* const kAxisNames[3] = {"X", "Y", "Z"};
static const char* const kSideNames[3] = {"low sides", "centres", "high sides"};

static float component(const XMFLOAT3& vector, int axis) {
    return axis == 0 ? vector.x : axis == 1 ? vector.y : vector.z;
}

std::vector<float> align_offsets(const std::vector<AxisRange>& ranges, AlignSide side) {
    std::vector<float> offsets(ranges.size(), 0.f);
    if (ranges.empty())
        return offsets;
    float low = ranges[0].low;
    float high = ranges[0].high;
    for (const AxisRange& range : ranges) {
        low = std::min(low, range.low);
        high = std::max(high, range.high);
    }
    for (size_t index = 0; index < ranges.size(); index++) {
        const AxisRange& range = ranges[index];
        if (side == ALIGN_MIN)
            offsets[index] = low - range.low;
        else if (side == ALIGN_MAX)
            offsets[index] = high - range.high;
        else
            offsets[index] = (low + high) / 2 - (range.low + range.high) / 2;
    }
    return offsets;
}
std::vector<float> distribute_offsets(const std::vector<AxisRange>& ranges) {
    std::vector<float> offsets(ranges.size(), 0.f);
    if (ranges.size() < 3)
        return offsets;
    std::vector<size_t> order(ranges.size());
    for (size_t index = 0; index < order.size(); index++)
        order[index] = index;
    auto centre = [&](size_t index) {
        return (ranges[index].low + ranges[index].high) / 2;
    };
    std::stable_sort(order.begin(), order.end(),
                     [&](size_t first, size_t second) { return centre(first) < centre(second); });
    float first = centre(order.front());
    float step = (centre(order.back()) - first) / (float)(order.size() - 1);
    for (size_t place = 0; place < order.size(); place++)
        offsets[order[place]] = first + step * (float)place - centre(order[place]);
    return offsets;
}

static std::vector<AxisRange> held_ranges(Editor& editor, int axis) {
    std::vector<AxisRange> ranges;
    for (const Held& item : editor.tools.held) {
        AxisRange range{item.startPos[axis], item.startPos[axis]};
        if (const Inst* inst = inst_of(editor.project, item.heldSel.list, item.heldSel.index)) {
            range.low = component(inst->wmin, axis);
            range.high = component(inst->wmax, axis);
        }
        ranges.push_back(range);
    }
    return ranges;
}
static bool move_held(Editor& editor, Renderer& renderer, int axis, const std::vector<float>& offsets,
                      const std::string& name) {
    begin_command(editor.project, name);
    for (size_t index = 0; index < editor.tools.held.size(); index++) {
        const Held& item = editor.tools.held[index];
        float position[3] = {item.startPos[0], item.startPos[1], item.startPos[2]};
        position[axis] += offsets[index];
        set_transform(editor.project, editor.vfs, renderer, item.heldSel, position, item.startRot, item.startScale,
                      item.pairs);
    }
    editor.tools.held.clear();
    return true;
}
bool align_selection(Editor& editor, Renderer& renderer, int axis, AlignSide side) {
    if (!hold_selection(editor) || editor.tools.held.size() < 2) {
        editor.tools.held.clear();
        return false;
    }
    std::vector<float> offsets = align_offsets(held_ranges(editor, axis), side);
    return move_held(editor, renderer, axis, offsets,
                     std::string("Align ") + kAxisNames[axis] + ": " + kSideNames[side]);
}
bool distribute_selection(Editor& editor, Renderer& renderer, int axis) {
    if (!hold_selection(editor) || editor.tools.held.size() < 3) {
        editor.tools.held.clear();
        return false;
    }
    std::vector<float> offsets = distribute_offsets(held_ranges(editor, axis));
    return move_held(editor, renderer, axis, offsets, std::string("Distribute along ") + kAxisNames[axis]);
}
