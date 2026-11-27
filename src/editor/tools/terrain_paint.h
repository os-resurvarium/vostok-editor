// Procedural ground painting for imported terrain.
#pragma once
#include "core/common.h"

struct Img;

// Where a layer grows: bands [min, max, soft edge] per input, the noise that moves the inputs, and a weight factor.
struct TerrainRule {
    bool on = false;
    float height[3] = {-1e9f, 1e9f, 0}, slope[3] = {0, 90, 0}, convex[3] = {-1e9f, 1e9f, 0}, flow[3] = {0, 1, 0},
          sediment[3] = {0, 1e9f, 0};
    float noiseScale = 40, noiseAmount = 0.35f, strength = 1;
};

struct TerrainLook {
    int droplets = 0, seed = 1;
    bool triplanar = true, stochastic = true;
    float heightBlend = 0.15f, macro = 0.12f, cavity = 0.25f;
};

// The analysis results, one value per height sample.
struct TerrainFields {
    std::vector<float> slope, convex, flow, sediment;
};

void paint_erode(std::vector<float>& heights, int columns, int rows, float cell, int droplets, int seed,
                 std::vector<float>& sediment);
float paint_fbm(float pointX, float pointY, int seed);
float paint_field_at(const std::vector<float>& field, int columns, int rows, float gridX, float gridZ);
void paint_fields(const std::vector<float>& heights, int columns, int rows, float cellX, float cellZ,
                  TerrainFields& fields);
bool paint_game_texture(Vfs& vfs, const std::string& name, Img& image);
void paint_mean(const Img& image, float mean[3]);
float paint_rule_weight(const TerrainRule& rule, int layer, float worldX, float worldZ, float height, float slope,
                        float convex, float flow, float sediment);
void paint_sample(const Img& image, const float mean[3], float worldX, float worldY, float worldZ, float tile,
                  const float normal[3], const TerrainLook& look, int seed, float out[3]);
