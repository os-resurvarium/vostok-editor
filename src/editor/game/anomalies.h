#pragma once
#include "core/common.h"
#include "project/project.h"

// 0.47 keeps the zones in client_objects, 0.69 in server_objects.damage_zones.
struct AnomRef {
    int list = L_CLIENT, index = -1;
};

// core and container are indices into client_objects.
struct AnomKind {
    std::string kind;
    int core = -1, container = -1;
    AnomRef zone, detector;
};

// parts: every object under the path prefix; the two collisions are shared by the spot's kinds.
struct AnomSpot {
    std::string path;
    std::vector<AnomRef> parts;
    std::vector<AnomKind> kinds;
    int collision = -1, detectCollision = -1;
};

struct Anomalies {
    // scannedCount: anom_count() at the scan; a change means the objects changed.
    std::vector<AnomSpot> spots;
    std::string scannedFor;
    size_t scannedCount = 0;
    // state indexes kAnomState; spot -1: none; effectDistance in metres.
    bool zoneOutlines = true, playEffects = true, applyToAll = true;
    int state = 1, spot = -1;
    float effectDistance = 60;
    char kind[64] = "";
};

void anom_scan(Project& project, Anomalies& anomalies);
int anom_spot_at(Project& project, Anomalies& anomalies, XMFLOAT3 point);
bool anom_set_particle(Project& project, Anomalies& anomalies, int spotIndex, const std::string& name);
void anomalies_draw(Editor& editor, Renderer& renderer, FXMMATRIX view, FXMVECTOR camPos, float dt);
void anomaly_lines(Project& project, Anomalies& anomalies, Renderer& renderer, FXMVECTOR camPos);
void ui_anomalies(Editor& editor, Renderer& renderer, UiState& ui, float width, float top);
