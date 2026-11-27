#include "ui/ui.h"
#include "app/editor.h"
#include "core/log.h"
#include "core/nodes.h"
#include "game/anomalies.h"
#include "project/project.h"
#include "render/models.h"

void ui_lighting_check(Project& project, Vfs& vfs, Log& log, UiState& ui) {
    if (ui.checkNow && project.loaded) {
        ui.checkNow = false;
        ui.issues.clear();
        int nIn = 0, nNear = 0, nOut = 0;  // (near / far are windows.h macros)
        for (auto& instance : project.inst) {
            if (instance.list != L_VISUAL || !instance.model || instance.model->surfaces.empty())
                continue;
            if (instance.probeScore <= 1)
                nIn++;
            else if (instance.probeScore <= 2)
                nNear++;
            else {
                nOut++;
                char message[200];
                snprintf(message, sizeof message, "mesh outside every probe box (x%.1f): %s", instance.probeScore,
                         instance.label.c_str());
                ui.issues.push_back({{instance.list, instance.index}, message});
            }
        }
        // SH9: 9 colours that describe the light from every direction.
        if (bc::Node* clients = list_node(project, L_CLIENT))
            for (int objectIndex = 0; objectIndex < (int)clients->kids.size(); objectIndex++) {
                bc::Node& object = clients->kids[objectIndex];
                if (gets(&object, "game_object_type") != "environment_probe")
                    continue;
                float sh0[3] = {0, 0, 0};
                bool hasLight = getv(&object, "sh_coefficient_0", sh0);
                bool finite = true;
                for (int coefficient = 0; coefficient < 9 && hasLight; coefficient++) {
                    float values[3];
                    if (getv(&object, ("sh_coefficient_" + std::to_string(coefficient)).c_str(), values))
                        for (float value : values)
                            finite &= std::isfinite(value);
                }
                std::string tex = gets(&object, "texture");
                if (hasLight && !finite)
                    ui.issues.push_back(
                        {{L_CLIENT, objectIndex}, "probe with NaN / infinite light: " + gets(&object, "name")});
                else if (hasLight && sh0[0] + sh0[1] + sh0[2] <= 0)
                    ui.issues.push_back(
                        {{L_CLIENT, objectIndex}, "probe without light (SH zero): " + gets(&object, "name")});
                if (hasLight && !tex.empty() && !vfs.exists("textures/environment_probes/" + tex + ".dds"))
                    ui.issues.push_back({{L_CLIENT, objectIndex}, "probe cube missing (reflections): " + tex});
            }
        for (size_t probeIndex = 0; probeIndex < project.probes.size(); probeIndex++) {
            std::vector<std::pair<float, size_t>> nearest;
            for (size_t other = 0; other < project.probes.size(); other++)
                if (other != probeIndex) {
                    XMFLOAT3 probePos = project.probes[probeIndex].pos, otherPos = project.probes[other].pos;
                    nearest.push_back({(probePos.x - otherPos.x) * (probePos.x - otherPos.x) +
                                           (probePos.y - otherPos.y) * (probePos.y - otherPos.y) +
                                           (probePos.z - otherPos.z) * (probePos.z - otherPos.z),
                                       other});
                }
            if (nearest.size() < 3)
                break;
            std::partial_sort(nearest.begin(), nearest.begin() + 3, nearest.end());
            // The first SH9 coefficient is the average over all directions.
            auto brightness = [](const Probe& probe) {
                return 0.3f * probe.sh[0].x + 0.59f * probe.sh[0].y + 0.11f * probe.sh[0].z;
            };
            float nearbyAverage =
                      (brightness(project.probes[nearest[0].second]) + brightness(project.probes[nearest[1].second]) +
                       brightness(project.probes[nearest[2].second])) /
                      3,
                  ratio = brightness(project.probes[probeIndex]) / std::max(nearbyAverage, 1e-6f);
            if (ratio > 8 || ratio < 1.f / 8) {
                char message[160];
                snprintf(message, sizeof message, "probe %.1fx as bright as its 3 nearest (at %.0f %.0f %.0f)", ratio,
                         project.probes[probeIndex].pos.x, project.probes[probeIndex].pos.y,
                         project.probes[probeIndex].pos.z);
                ui.issues.push_back({{}, message});
            }
        }
        bc::Node* environment = env_node(project);
        if (!environment)
            ui.issues.push_back({{}, "no environment object"});
        else if (getf(environment, "use_sun", 1) > 0 && getf(environment, "sun_elevation", 45) <= 0)
            ui.issues.push_back({{}, "sun below the horizon while use_sun is on"});
        char message[200];
        snprintf(message, sizeof message, "%d meshes inside a probe box, %d near one, %d outside every box; %d probes",
                 nIn, nNear, nOut, (int)project.probes.size());
        ui.issues.insert(ui.issues.begin(), {{}, message});
        log.status = "lighting check: " + std::to_string(ui.issues.size() - 1) + " issues (Lighting panel)";
    }
}
