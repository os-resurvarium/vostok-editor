// Procedural ground painting for imported terrain, on the CPU at bake time.
#include "tools/terrain_paint.h"
#include "game/imported_model.h"
#include "tools/terrain_import.h"

static float paint_hash(int gridX, int gridY, int seed) {
    uint32_t hash = (uint32_t)gridX * 374761393u + (uint32_t)gridY * 668265263u + (uint32_t)seed * 2246822519u;
    hash = (hash ^ (hash >> 13)) * 1274126177u;
    return ((hash ^ (hash >> 16)) & 0xffffff) / 16777215.f;
}
static float paint_value_noise(float pointX, float pointY, int seed) {
    int cellX = (int)floorf(pointX), cellY = (int)floorf(pointY);
    float fracX = pointX - cellX, fracY = pointY - cellY;
    float smoothX = fracX * fracX * (3 - 2 * fracX), smoothY = fracY * fracY * (3 - 2 * fracY);
    float corner00 = paint_hash(cellX, cellY, seed), corner10 = paint_hash(cellX + 1, cellY, seed),
          corner01 = paint_hash(cellX, cellY + 1, seed), corner11 = paint_hash(cellX + 1, cellY + 1, seed);
    return (corner00 * (1 - smoothX) + corner10 * smoothX) * (1 - smoothY) +
           (corner01 * (1 - smoothX) + corner11 * smoothX) * smoothY;
}
float paint_fbm(float pointX, float pointY, int seed) {
    float sum = 0, amplitude = 0.5f, norm = 0;
    for (int octave = 0; octave < 5; octave++) {
        sum += amplitude * paint_value_noise(pointX, pointY, seed + octave * 17);
        norm += amplitude;
        pointX *= 2.03f;
        pointY *= 2.03f;
        amplitude *= 0.5f;
    }
    return sum / norm;
}
static float paint_warped(float pointX, float pointY, int seed) {
    float warpX = paint_fbm(pointX + 5.2f, pointY + 1.3f, seed + 101) - 0.5f,
          warpY = paint_fbm(pointX + 9.7f, pointY + 2.8f, seed + 211) - 0.5f;
    return paint_fbm(pointX + 1.6f * warpX, pointY + 1.6f * warpY, seed);
}

// Particle hydraulic erosion after H. T. Beyer 2015. cell: metres between samples; sediment: metres deposited (+)
// or removed (-) per sample.
void paint_erode(std::vector<float>& heights, int columns, int rows, float cell, int droplets, int seed,
                 std::vector<float>& sediment) {
    const float inertia = 0.05f, capacityFactor = 4, minCapacity = 0.01f, depositRate = 0.3f, erodeRate = 0.3f,
                evaporate = 0.01f, gravity = 4;
    const int lifetime = 30, radius = 3;
    std::vector<float> grid(heights.size());
    for (size_t sample = 0; sample < heights.size(); sample++)
        grid[sample] = heights[sample] / cell;  // in cell units
    sediment.assign(heights.size(), 0);

    auto height_gradient = [&](float pointX, float pointY, float& gradX, float& gradY) {
        int cellX = std::clamp((int)pointX, 0, columns - 2), cellY = std::clamp((int)pointY, 0, rows - 2);
        float fracX = pointX - cellX, fracY = pointY - cellY;
        float nw = grid[(size_t)cellY * columns + cellX], ne = grid[(size_t)cellY * columns + cellX + 1],
              sw = grid[(size_t)(cellY + 1) * columns + cellX], se = grid[(size_t)(cellY + 1) * columns + cellX + 1];
        gradX = (ne - nw) * (1 - fracY) + (se - sw) * fracY;
        gradY = (sw - nw) * (1 - fracX) + (se - ne) * fracX;
        return nw * (1 - fracX) * (1 - fracY) + ne * fracX * (1 - fracY) + sw * (1 - fracX) * fracY +
               se * fracX * fracY;
    };
    // Own generator so the same seed gives the same ground everywhere.
    uint32_t state = (uint32_t)seed * 747796405u + 2891336453u;
    auto random = [&]() {
        state = state * 1664525u + 1013904223u;
        return (state >> 8) / 16777216.f;
    };

    for (int drop = 0; drop < droplets; drop++) {
        float posX = random() * (columns - 2), posY = random() * (rows - 2), dirX = 0, dirY = 0, speed = 1, water = 1,
              carried = 0;
        for (int step = 0; step < lifetime; step++) {
            int cellX = (int)posX, cellY = (int)posY;
            float fracX = posX - cellX, fracY = posY - cellY, gradX, gradY;
            float here = height_gradient(posX, posY, gradX, gradY);
            dirX = dirX * inertia - gradX * (1 - inertia);
            dirY = dirY * inertia - gradY * (1 - inertia);
            float length = sqrtf(dirX * dirX + dirY * dirY);
            if (length < 1e-6f)
                break;
            dirX /= length;
            dirY /= length;
            posX += dirX;
            posY += dirY;
            if (posX < 0 || posY < 0 || posX >= columns - 2 || posY >= rows - 2)
                break;

            float there = height_gradient(posX, posY, gradX, gradY), dropHeight = there - here;
            float capacity = std::max(-dropHeight * speed * water * capacityFactor, minCapacity);
            if (carried > capacity || dropHeight > 0) {
                float amount = dropHeight > 0 ? std::min(dropHeight, carried) : (carried - capacity) * depositRate;
                carried -= amount;
                const float share[4] = {(1 - fracX) * (1 - fracY), fracX * (1 - fracY), (1 - fracX) * fracY,
                                        fracX * fracY};
                const size_t at[4] = {(size_t)cellY * columns + cellX, (size_t)cellY * columns + cellX + 1,
                                      (size_t)(cellY + 1) * columns + cellX, (size_t)(cellY + 1) * columns + cellX + 1};
                for (int corner = 0; corner < 4; corner++) {
                    grid[at[corner]] += amount * share[corner];
                    sediment[at[corner]] += amount * share[corner] * cell;
                }
            } else {
                float amount = std::min((capacity - carried) * erodeRate, -dropHeight), total = 0;
                for (int offsetY = -radius; offsetY <= radius; offsetY++)
                    for (int offsetX = -radius; offsetX <= radius; offsetX++) {
                        int sampleX = cellX + offsetX, sampleY = cellY + offsetY;
                        float distance = sqrtf((float)(offsetX * offsetX + offsetY * offsetY));
                        if (sampleX < 0 || sampleY < 0 || sampleX >= columns || sampleY >= rows || distance > radius)
                            continue;
                        total += radius - distance;
                    }
                for (int offsetY = -radius; offsetY <= radius && total > 0; offsetY++)
                    for (int offsetX = -radius; offsetX <= radius; offsetX++) {
                        int sampleX = cellX + offsetX, sampleY = cellY + offsetY;
                        float distance = sqrtf((float)(offsetX * offsetX + offsetY * offsetY));
                        if (sampleX < 0 || sampleY < 0 || sampleX >= columns || sampleY >= rows || distance > radius)
                            continue;
                        float take =
                            std::min(amount * (radius - distance) / total, grid[(size_t)sampleY * columns + sampleX]);
                        grid[(size_t)sampleY * columns + sampleX] -= take;
                        sediment[(size_t)sampleY * columns + sampleX] -= take * cell;
                        carried += take;
                    }
            }
            speed = sqrtf(std::max(speed * speed + dropHeight * gravity, 0.f));
            water *= 1 - evaporate;
        }
    }
    for (size_t sample = 0; sample < heights.size(); sample++)
        heights[sample] = grid[sample] * cell;
}

// slope in degrees; cellX / cellZ: metres between samples.
void paint_fields(const std::vector<float>& heights, int columns, int rows, float cellX, float cellZ,
                  TerrainFields& fields) {
    size_t count = heights.size();
    fields.slope.assign(count, 0);
    fields.convex.assign(count, 0);
    fields.flow.assign(count, 0);
    auto at = [&](int column, int row) {
        return heights[(size_t)std::clamp(row, 0, rows - 1) * columns + std::clamp(column, 0, columns - 1)];
    };

    for (int row = 0; row < rows; row++)
        for (int column = 0; column < columns; column++) {
            float gradX = (at(column + 1, row) - at(column - 1, row)) / (2 * cellX),
                  gradZ = (at(column, row + 1) - at(column, row - 1)) / (2 * cellZ);
            fields.slope[(size_t)row * columns + column] =
                XMConvertToDegrees(atanf(sqrtf(gradX * gradX + gradZ * gradZ)));
        }

    // Curvature: height above the local mean at about 3 m and 15 m, box means from a summed-area table.
    std::vector<double> sums((size_t)(columns + 1) * (rows + 1), 0);
    for (int row = 0; row < rows; row++)
        for (int column = 0; column < columns; column++)
            sums[(size_t)(row + 1) * (columns + 1) + column + 1] =
                heights[(size_t)row * columns + column] + sums[(size_t)row * (columns + 1) + column + 1] +
                sums[(size_t)(row + 1) * (columns + 1) + column] - sums[(size_t)row * (columns + 1) + column];
    auto mean = [&](int column, int row, int boxRadius) {
        int x0 = std::max(column - boxRadius, 0), y0 = std::max(row - boxRadius, 0),
            x1 = std::min(column + boxRadius + 1, columns), y1 = std::min(row + boxRadius + 1, rows);
        double sum = sums[(size_t)y1 * (columns + 1) + x1] - sums[(size_t)y0 * (columns + 1) + x1] -
                     sums[(size_t)y1 * (columns + 1) + x0] + sums[(size_t)y0 * (columns + 1) + x0];
        return (float)(sum / ((x1 - x0) * (y1 - y0)));
    };
    float cell = (cellX + cellZ) / 2;
    int nearRadius = std::max(1, (int)lroundf(3 / cell)), farRadius = std::max(2, (int)lroundf(15 / cell));
    for (int row = 0; row < rows; row++)
        for (int column = 0; column < columns; column++) {
            float height = heights[(size_t)row * columns + column];
            fields.convex[(size_t)row * columns + column] =
                0.6f * (height - mean(column, row, nearRadius)) + 0.4f * (height - mean(column, row, farRadius));
        }

    // D8 flow: each cell passes its water to its steepest lower neighbour, highest cells first.
    std::vector<uint32_t> order(count);
    for (uint32_t sample = 0; sample < count; sample++)
        order[sample] = sample;
    auto higher = [&](uint32_t first, uint32_t second) {
        return heights[first] > heights[second];
    };
    std::sort(order.begin(), order.end(), higher);
    std::vector<float> water(count, 1);
    for (uint32_t sample : order) {
        int column = (int)(sample % columns), row = (int)(sample / columns);
        float best = 0;
        int target = -1;
        for (int offsetY = -1; offsetY <= 1; offsetY++)
            for (int offsetX = -1; offsetX <= 1; offsetX++) {
                int nearX = column + offsetX, nearY = row + offsetY;
                if ((!offsetX && !offsetY) || nearX < 0 || nearY < 0 || nearX >= columns || nearY >= rows)
                    continue;
                float drop = (heights[sample] - heights[(size_t)nearY * columns + nearX]) /
                             sqrtf((float)(offsetX * offsetX + offsetY * offsetY));
                if (drop > best) {
                    best = drop;
                    target = nearY * columns + nearX;
                }
            }
        if (target >= 0)
            water[target] += water[sample];
    }
    float most = *std::max_element(water.begin(), water.end());
    for (size_t sample = 0; sample < count; sample++)
        fields.flow[sample] = logf(water[sample]) / logf(std::max(most, 2.f));
}

float paint_field_at(const std::vector<float>& field, int columns, int rows, float gridX, float gridZ) {
    if (field.empty())
        return 0;
    gridX = std::clamp(gridX, 0.f, (float)(columns - 1));
    gridZ = std::clamp(gridZ, 0.f, (float)(rows - 1));
    int x0 = std::min((int)gridX, columns - 2), z0 = std::min((int)gridZ, rows - 2);
    float fracX = gridX - x0, fracZ = gridZ - z0;
    const float* rowNear = &field[(size_t)z0 * columns + x0];
    const float* rowFar = rowNear + columns;
    return (rowNear[0] * (1 - fracX) + rowNear[1] * fracX) * (1 - fracZ) +
           (rowFar[0] * (1 - fracX) + rowFar[1] * fracX) * fracZ;
}

static float paint_band(float value, const float band[3]) {
    if (band[2] <= 0)
        return value >= band[0] && value <= band[1] ? 1.f : 0.f;
    float in = std::clamp((value - (band[0] - band[2])) / band[2], 0.f, 1.f),
          out = std::clamp(((band[1] + band[2]) - value) / band[2], 0.f, 1.f);
    in = in * in * (3 - 2 * in);
    out = out * out * (3 - 2 * out);
    return std::min(in, out);
}

// Noise moves the inputs, not the weight, so borders wander instead of fading.
float paint_rule_weight(const TerrainRule& rule, int layer, float worldX, float worldZ, float height, float slope,
                        float convex, float flow, float sediment) {
    float noise = rule.noiseAmount > 0
                      ? (paint_warped(worldX / rule.noiseScale, worldZ / rule.noiseScale, 7919 * (layer + 1)) - 0.5f) *
                            2 * rule.noiseAmount
                      : 0;
    return rule.strength * paint_band(height + noise * 8, rule.height) * paint_band(slope + noise * 12, rule.slope) *
           paint_band(convex + noise * 0.4f, rule.convex) * paint_band(flow + noise * 0.15f, rule.flow) *
           paint_band(sediment + noise * 0.1f, rule.sediment);
}

// Stochastic texturing (Heitz & Neyret 2018): three random offsets on a triangle grid, variance-preserving blend.
static void paint_stochastic(const Img& image, float texU, float texV, const float mean[3], float out[3], int seed) {
    float scaledU = texU * 3.4641f, scaledV = texV * 3.4641f;               // about two grid cells per texture repeat
    float skewX = scaledU - 0.57735f * scaledV, skewY = 1.1547f * scaledV;  // skew onto the triangle grid
    int baseX = (int)floorf(skewX), baseY = (int)floorf(skewY);
    float fracX = skewX - baseX, fracY = skewY - baseY, fracZ = 1 - fracX - fracY;

    int cornerX[3], cornerY[3];
    float cornerWeight[3];
    if (fracZ > 0) {
        cornerX[0] = baseX;
        cornerY[0] = baseY;
        cornerX[1] = baseX;
        cornerY[1] = baseY + 1;
        cornerX[2] = baseX + 1;
        cornerY[2] = baseY;
        cornerWeight[0] = fracZ;
        cornerWeight[1] = fracY;
        cornerWeight[2] = fracX;
    } else {
        cornerX[0] = baseX + 1;
        cornerY[0] = baseY + 1;
        cornerX[1] = baseX + 1;
        cornerY[1] = baseY;
        cornerX[2] = baseX;
        cornerY[2] = baseY + 1;
        cornerWeight[0] = -fracZ;
        cornerWeight[1] = 1 - fracY;
        cornerWeight[2] = 1 - fracX;
    }

    float sum[3] = {0, 0, 0}, norm = 0;
    for (int corner = 0; corner < 3; corner++) {
        float offsetU = paint_hash(cornerX[corner], cornerY[corner], seed),
              offsetV = paint_hash(cornerX[corner], cornerY[corner], seed + 1),
              weight = cornerWeight[corner] * cornerWeight[corner] * cornerWeight[corner];  // sharper triangles
        for (int channel = 0; channel < 3; channel++)
            sum[channel] +=
                weight * (terrain_sample(image, texU + offsetU, texV + offsetV, channel, true) - mean[channel]);
        norm += weight * weight;
    }
    for (int channel = 0; channel < 3; channel++)
        out[channel] = std::clamp(mean[channel] + sum[channel] / std::max(sqrtf(norm), 1e-4f), 0.f, 1.f);
}

void paint_mean(const Img& image, float mean[3]) {
    double sum[3] = {0, 0, 0};
    size_t pixels = image.pixels.size() / 4;
    for (size_t pixel = 0; pixel < pixels; pixel++)
        for (int channel = 0; channel < 3; channel++)
            sum[channel] += image.pixels[pixel * 4 + channel] / 255.0;
    for (int channel = 0; channel < 3; channel++)
        mean[channel] = pixels ? (float)(sum[channel] / pixels) : 0.5f;
}

// Triplanar: steep ground samples the side projections, so cliffs get no stretched stripes.
void paint_sample(const Img& image, const float mean[3], float worldX, float worldY, float worldZ, float tile,
                  const float normal[3], const TerrainLook& look, int seed, float out[3]) {
    auto one = [&](float texU, float texV, float rgb[3]) {
        if (look.stochastic)
            paint_stochastic(image, texU, texV, mean, rgb, seed);
        else
            for (int channel = 0; channel < 3; channel++)
                rgb[channel] = terrain_sample(image, texU, texV, channel, true);
    };
    float weightY = powf(fabsf(normal[1]), 4), weightX = powf(fabsf(normal[0]), 4), weightZ = powf(fabsf(normal[2]), 4),
          total = weightX + weightY + weightZ;
    if (!look.triplanar || weightY / total > 0.97f) {
        one(worldX / tile, worldZ / tile, out);
        return;
    }
    float top[3], sideX[3], sideZ[3];
    one(worldX / tile, worldZ / tile, top);
    one(worldZ / tile, -worldY / tile, sideX);
    one(worldX / tile, -worldY / tile, sideZ);
    for (int channel = 0; channel < 3; channel++)
        out[channel] = (top[channel] * weightY + sideX[channel] * weightX + sideZ[channel] * weightZ) / total;
}

// One 4 x 4 DXT1 / DXT5 block into 16 BGRA pixels.
static void paint_dxt_block(const uint8_t* block, bool dxt5, uint8_t out[16][4]) {
    const uint8_t* colour = dxt5 ? block + 8 : block;
    uint16_t colour0 = (uint16_t)(colour[0] | colour[1] << 8), colour1 = (uint16_t)(colour[2] | colour[3] << 8);
    uint32_t bits = colour[4] | colour[5] << 8 | colour[6] << 16 | (uint32_t)colour[7] << 24;
    int palette[4][4];
    auto expand = [](uint16_t packed, int* entry) {
        entry[2] = ((packed >> 11) & 31) * 255 / 31;
        entry[1] = ((packed >> 5) & 63) * 255 / 63;
        entry[0] = (packed & 31) * 255 / 31;
        entry[3] = 255;
    };
    expand(colour0, palette[0]);
    expand(colour1, palette[1]);
    for (int channel = 0; channel < 4; channel++) {
        if (colour0 > colour1 || dxt5) {
            palette[2][channel] = (2 * palette[0][channel] + palette[1][channel]) / 3;
            palette[3][channel] = (palette[0][channel] + 2 * palette[1][channel]) / 3;
        } else {
            palette[2][channel] = (palette[0][channel] + palette[1][channel]) / 2;
            palette[3][channel] = 0;
        }
    }
    for (int pixel = 0; pixel < 16; pixel++)
        for (int channel = 0; channel < 4; channel++)
            out[pixel][channel] = (uint8_t)palette[(bits >> (2 * pixel)) & 3][channel];

    if (dxt5) {
        int alpha0 = block[0], alpha1 = block[1], alphaPalette[8] = {alpha0, alpha1};
        if (alpha0 > alpha1)
            for (int step = 1; step < 7; step++)
                alphaPalette[step + 1] = ((7 - step) * alpha0 + step * alpha1) / 7;
        else {
            for (int step = 1; step < 5; step++)
                alphaPalette[step + 1] = ((5 - step) * alpha0 + step * alpha1) / 5;
            alphaPalette[6] = 0;
            alphaPalette[7] = 255;
        }
        uint64_t alpha = 0;
        for (int byteIndex = 0; byteIndex < 6; byteIndex++)
            alpha |= (uint64_t)block[2 + byteIndex] << (8 * byteIndex);
        for (int pixel = 0; pixel < 16; pixel++)
            out[pixel][3] = (uint8_t)alphaPalette[(alpha >> (3 * pixel)) & 7];
    }
}

// Top mip only; normal maps (name with nmap / _n) are turned back into RGB.
bool paint_game_texture(Vfs& vfs, const std::string& name, Img& image) {
    // .dds header: format at byte 84, height and width at 12 and 16, pixel data from byte 128.
    std::vector<uint8_t> data;
    if (!vfs.read("textures/" + name + ".dds", data, false) || data.size() < 128)
        return false;
    bool dxt1 = !memcmp(&data[84], "DXT1", 4), dxt5 = !memcmp(&data[84], "DXT5", 4);
    if (!dxt1 && !dxt5)
        return false;
    uint32_t height, width;
    memcpy(&height, &data[12], 4);
    memcpy(&width, &data[16], 4);
    int blocksX = std::max(1u, (width + 3) / 4), blocksY = std::max(1u, (height + 3) / 4), blockSize = dxt1 ? 8 : 16;
    if (128 + (size_t)blocksX * blocksY * blockSize > data.size())
        return false;
    image.width = (int)width;
    image.height = (int)height;
    image.pixels.assign((size_t)width * height * 4, 255);
    image.alpha = false;
    bool normal =
        name.find("nmap") != std::string::npos || (name.size() > 2 && name.compare(name.size() - 2, 2, "_n") == 0);

    for (int blockY = 0; blockY < blocksY; blockY++)
        for (int blockX = 0; blockX < blocksX; blockX++) {
            uint8_t block[16][4];
            paint_dxt_block(&data[128 + ((size_t)blockY * blocksX + blockX) * blockSize], dxt5, block);
            for (int pixel = 0; pixel < 16; pixel++) {
                int pixelX = blockX * 4 + (pixel & 3), pixelY = blockY * 4 + (pixel >> 2);
                if (pixelX >= (int)width || pixelY >= (int)height)
                    continue;
                uint8_t* target = &image.pixels[((size_t)pixelY * width + pixelX) * 4];
                if (normal && dxt5) {  // DXT5nm: x in alpha, y in green, z rebuilt from them
                    float normalX = block[pixel][3] / 127.5f - 1, normalY = block[pixel][1] / 127.5f - 1,
                          normalZ = sqrtf(std::max(0.f, 1 - normalX * normalX - normalY * normalY));
                    target[2] = (uint8_t)((normalX + 1) * 127.5f);
                    target[1] = (uint8_t)((normalY + 1) * 127.5f);
                    target[0] = (uint8_t)((normalZ + 1) * 127.5f);
                    target[3] = 255;
                } else
                    memcpy(target, block[pixel], 4);
            }
        }
    return true;
}
