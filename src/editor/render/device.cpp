// The Direct3D 11 device, the window's targets, the scene shaders (HLSL text) and the shared render states.
#include "render/device.h"
#include "render/d3d_debug.h"
#include "render/renderer.h"
#include "render/scene.h"
#include "render/textures.h"

// The shaders for models, sky, shadow casters and lines.
static const char* kShader = R"(
// Must match FrameCB in the C++ code.
cbuffer Frame : register(b0) {
    float4x4 viewProj;
    float4x4 shadowVP;      // near shadow cascade
    float4x4 invViewProj;
    float4 sunDir;          // xyz toward the sun, w: sun on
    float4 sunColor;
    float4 fogColor;        // rgb colour, w: density
    float4 camPos;          // xyz camera position, w: exposure multiplier
    float4 opts;            // x: normal maps, y: shadows, z: flip vertex blend, w: 0 lit, 1 unlit, 2 debug
    float4 skyTop;          // sky colour overhead (0.47 maps: the rayleigh layer's colour)
    float4 fogParams;       // x: fog base height, y: fog falloff height, z: fog start distance, w: game view
    // apA-apG: the game view's aerial perspective, as the game's sun_lighting.ps gets it (its cbuffer 4).
    // A 0.47 map in the plain view uses apA-apD for its own fog instead (see fog047).
    float4 apA;             // fog_density x 0.001, fog_base_height, 1 / fog_falloff_height, fog_start_dist
    float4 apB;             // rgb fog_tint, w fog_mie_phase_function_g
    float4 apC;             // x fog_shadow_distance, w on (z: 0.47 map fog on)
    float4 apD;             // translucency_dir_scale, _amb_scale, _normal_distortion, _dir_power
    float4 apE;             // xyz light travel direction, w cloud_altitude (km)
    float4 apF;             // cloud_shadow_opacity, cloud_shadow_power, cloud rotation, on
    float4x4 shadowVP2;     // far shadow cascade
    float4 apG;             // sun hue (sun_tint divided by its largest component)
    float4 probeGrid;       // the probe grid: xy its corner (world x, z), z cells per metre
    int4 probeGridSize;     // x columns, y rows (0: no probes)
};

// Must match ObjectCB in the C++ code.
cbuffer Object : register(b1) {
    float4x4 world;
    float4 shc[9];          // the object's ambient light as SH9 (see shIrr)
    float4 tint;            // rgb colour mixed in by a
    float4 mat;             // x: alpha test (< 0 off), y: vertex blend, z: normal map,
                            // w: 0 opaque, 1 blended, 2 multiply
    float4 albedoColor;
    float4 mat2;            // x: translucency texture bound, y: terrain base albedo bound
    float4 lighting;        // x: the probes light it (game lighting)
    float4 layerTile;       // layered terrain and terrain: tile factors of layers 0-3
    float4 layerTile2;      // x tile factor of layer 4, y of the mask, z layered terrain on, w terrain on
    float4 layerColor[5];
    float4 surface;         // smoothness = x + y t_smoothness.g, metalness = z + w t_metalness.g (game lighting)
};

Texture2D tAlbedo : register(t0);
Texture2D tBlend : register(t1);
Texture2D tNormal : register(t2);
Texture2D tShadow : register(t3);
Texture2D tScat : register(t4);
Texture2D tTrans : register(t5);
Texture2D tClouds : register(t6);
Texture2D tShadow2 : register(t7);
Texture2D tLayerMask : register(t9);
Texture2D tLayer0 : register(t10);
Texture2D tLayer1 : register(t11);
Texture2D tLayer2 : register(t12);
Texture2D tLayer3 : register(t13);
Texture2D tLayer4 : register(t14);
Texture2D tSmoothness : register(t15);
Texture2D tMetalness : register(t16);
Texture2D tDfg : register(t17);                 // the game's specular lookup (textures/engine/dfg_1)
TextureCubeArray tProbeCubes : register(t18);   // the probes' reflection cubes
Texture2D tLayerNormal0 : register(t19);        // terrain: the layers' normal maps
Texture2D tLayerNormal1 : register(t20);
Texture2D tLayerNormal2 : register(t21);
Texture2D tLayerNormal3 : register(t22);
SamplerState sClamp : register(s2);
SamplerState sWrap : register(s0);
SamplerComparisonState sCmp : register(s1);

struct VertexIn {
    float3 pos : POSITION;
    float3 normal : NORMAL;
    float3 tangent : TANGENT;
    float3 binormal : BINORMAL;
    float2 uv : TEXCOORD0;
    float4 col : COLOR;
};
struct PixelIn {
    float4 pos : SV_Position;
    float3 worldPos : TEXCOORD1;
    float3 normal : NORMAL;
    float3 tangent : TANGENT;
    float3 binormal : BINORMAL;
    float2 uv : TEXCOORD0;
    float4 col : COLOR;
};

PixelIn vs_main(VertexIn input) {
    PixelIn output;
    float4 worldPos = mul(float4(input.pos, 1), world);
    output.worldPos = worldPos.xyz;
    output.pos = mul(worldPos, viewProj);
    float3x3 rotation = (float3x3)world;
    output.normal = mul(input.normal, rotation);
    output.tangent = mul(input.tangent, rotation);
    output.binormal = mul(input.binormal, rotation);
    output.uv = input.uv;
    output.col = input.col;
    return output;
}

// Ambient light arriving at a surface facing `normal`, from the object's SH9.
// SH9 (spherical harmonics): 9 numbers describing the light from every direction. D3DX-style real SH,
// engine axes (y up); the factors 1, 2/3 and 1/4 turn incoming light into what a surface receives.
float3 shIrr(float3 normal) {
    float3 irradiance = shc[0].rgb * 0.282095;
    irradiance += (2.0 / 3.0) * 0.488603
                  * (-shc[1].rgb * normal.y + shc[2].rgb * normal.z - shc[3].rgb * normal.x);
    irradiance += 0.25 * (1.092548 * (shc[4].rgb * normal.x * normal.y - shc[5].rgb * normal.y * normal.z
                                      - shc[7].rgb * normal.x * normal.z)
                          + 0.315392 * shc[6].rgb * (3 * normal.z * normal.z - 1)
                          + 0.546274 * shc[8].rgb * (normal.x * normal.x - normal.y * normal.y));
    return max(irradiance, 0);
}

// Cloud shadow (the game's cloud_shadows.ps): 1 = no cloud between the point and the sun.
float cloudShadow(float3 worldPos) {
    if (apF.w <= 0)
        return 1;
    // Work in km, the planet's centre at the origin; the clouds are a sphere of radius 6360 + cloud_altitude.
    float cloudRadius = 6360 + apE.w;
    float3 pointKm = float3(worldPos.x * 0.001, worldPos.y * 0.001 + 6360, worldPos.z * 0.001);
    float pointSq = dot(pointKm, pointKm);
    if (pointSq >= cloudRadius * cloudRadius)
        return 1;
    // Follow the ray toward the sun until it meets the cloud sphere.
    float along = dot(pointKm, apE.xyz);
    float hitDistance = along + sqrt(cloudRadius * cloudRadius - (pointSq - along * along));
    float3 hitDir = normalize(worldPos * 0.001 - hitDistance * apE.xyz);
    // Read the sky clouds texture there (azimuth / zenith mapping plus rotation); its alpha is the cover.
    float2 cloudUv = float2(atan2(hitDir.z, hitDir.x) * 0.159155 + apF.z, acos(hitDir.y) * 0.636620);
    float cover = tClouds.SampleLevel(sWrap, cloudUv, 0).a;
    return 1 - min(pow(cover * apF.x, apF.y), 1);
}

// A light probe as the C++ code uploads it (the game's box and sphere environment probes).
struct GProbe {
    float4 c0, c1, c2;      // rows of the world-to-probe-box matrix
    float4 inner, outer;    // fade start and end per axis; inner.w: fade power, outer.w: directional factor
                            // inner.y > 0: a box probe; a sphere probe has inner.y = 0
    float4 sh[9];
    float4 center;          // xyz the probe's position, w its cube in tProbeCubes (-1: none)
    float4 reflect;         // x parallax correction on, y light scale of the cube, z its last mip
};
StructuredBuffer<GProbe> gProbes : register(t8);
StructuredBuffer<uint2> gProbeCells : register(t23);  // per probe grid cell: its first entry in gProbeList, count
StructuredBuffer<uint> gProbeList : register(t24);    // probe indices

// One probe's ambient light (the game's environment_probe.ps): its SH9 with the directional bands scaled by
// directional_factor x (1 - translucency)^2; translucent surfaces add the back side's light (SH at -normal).
float3 probeSh(GProbe probe, float3 normal, float translucency) {
    float3 band0 = probe.sh[0].rgb * 0.282095;
    float3 directional = (1 - translucency) * (1 - translucency) * probe.outer.w;
    float3 front = (2.0 / 3.0) * 0.488603
                       * (-probe.sh[1].rgb * normal.y + probe.sh[2].rgb * normal.z
                          - probe.sh[3].rgb * normal.x)
                   + 0.25 * (1.092548 * (probe.sh[4].rgb * normal.x * normal.y
                                         - probe.sh[5].rgb * normal.y * normal.z
                                         - probe.sh[7].rgb * normal.x * normal.z)
                             + 0.315392 * probe.sh[6].rgb * (3 * normal.z * normal.z - 1)
                             + 0.546274 * probe.sh[8].rgb * (normal.x * normal.x - normal.y * normal.y));
    float3 light = max(band0 + directional * front, 0);
    if (translucency > 0.04) {
        // The same bands for the opposite direction (band 1 flips its sign, band 2 does not).
        float3 back = (2.0 / 3.0) * 0.488603
                          * (probe.sh[1].rgb * normal.y - probe.sh[2].rgb * normal.z
                             + probe.sh[3].rgb * normal.x)
                      + 0.25 * (1.092548 * (probe.sh[4].rgb * normal.x * normal.y
                                            - probe.sh[5].rgb * normal.y * normal.z
                                            - probe.sh[7].rgb * normal.x * normal.z)
                                + 0.315392 * probe.sh[6].rgb * (3 * normal.z * normal.z - 1)
                                + 0.546274 * probe.sh[8].rgb * (normal.x * normal.x - normal.y * normal.y));
        light = light * (1 - translucency * 0.5) + max(band0 + directional * back, 0) * translucency * 0.5;
    }
    return light;
}

// How much a point is inside a probe (0-1): per axis between its inner and outer size, the three multiplied (a box),
// or the same on the distance from its centre (a sphere); local: the point in the probe's box space.
float probeWeight(GProbe probe, float3 local) {
    if (probe.inner.y > 0) {
        float3 fade = saturate(max(probe.outer.xyz * abs(local) - probe.inner.xyz, 0)
                               / max(probe.outer.xyz - probe.inner.xyz, 1e-3));
        float3 axisWeight = pow(1 - fade, probe.inner.w);
        return axisWeight.x * axisWeight.y * axisWeight.z;
    }
    return pow(1 - saturate(max(length(local * probe.outer.xyz) - probe.inner.x, 0)
                            / max(probe.outer.x - probe.inner.x, 1e-3)),
               probe.inner.w);
}

// A probe's reflected light toward dir (the game's environment_probe.ps): with parallax correction the ray meets the
// probe's box and the cube is read from the probe's position toward that point. The cube stores sqrt(light) / m in
// rgb and m / (1 + m) in alpha. Not confirmed against the game: the mip for a roughness r is log2(r) / 0.85 + the
// last mip.
float3 probeReflection(GProbe probe, float3 worldPos, float3 local, float3 dir, float roughness) {
    if (probe.center.w < 0)
        return 0;
    float3 lookup = dir;
    if (probe.reflect.x > 0) {
        float3 localDir = float3(dot(dir, probe.c0.xyz), dot(dir, probe.c1.xyz), dot(dir, probe.c2.xyz));
        float3 toWall = max((1 - local) / localDir, (-1 - local) / localDir);
        lookup = worldPos + dir * min(min(toWall.x, toWall.y), toWall.z) - probe.center.xyz;
    }
    float mip = max(log2(roughness) * 1.176471 + probe.reflect.z, 0);
    float4 stored = tProbeCubes.SampleLevel(sWrap, float4(lookup, probe.center.w), mip);
    float3 root = stored.rgb * (stored.a / max(1 - stored.a, 0.004));
    return root * root * probe.reflect.y;
}

// Light from every probe whose box reaches the point (the list of its probe grid cell): each probe's ambient light and
// reflection (toward reflectDir) weighted by how deep the point is inside it, the sums divided by max(sum of weights,
// 1). Weakly covered points get darker and a point outside every probe is black, as in the game.
float3 probeLight(float3 worldPos, float3 normal, float translucency, float3 reflectDir, float roughness,
                  out float3 reflection) {
    float3 sum = 0;
    reflection = 0;
    float weightSum = 0;
    int2 cell = (int2)floor((worldPos.xz - probeGrid.xy) * probeGrid.z);
    uint2 entries = 0;
    if (all(cell >= 0) && all(cell < probeGridSize.xy))
        entries = gProbeCells[cell.y * probeGridSize.x + cell.x];
    [loop] for (uint entry = entries.x; entry < entries.x + entries.y; entry++) {
        GProbe probe = gProbes[gProbeList[entry]];
        float3 local = float3(dot(float4(worldPos, 1), probe.c0), dot(float4(worldPos, 1), probe.c1),
                              dot(float4(worldPos, 1), probe.c2));
        float weight = probeWeight(probe, local);
        if (weight > 0) {
            sum += probeSh(probe, normal, translucency) * weight;
            reflection += probeReflection(probe, worldPos, local, reflectDir, roughness) * weight;
            weightSum += weight;
        }
    }
    reflection /= max(weightSum, 1);
    return sum / max(weightSum, 1);
}

// The game's sun shadow filters (shadow_mask.ps; the high and ultra presets use filter 2 on the near cascades, 1 on
// the rest): bilinear depth comparisons at offsets and weights that make a 3 x 3 (4 taps) or 5 x 5 (9 taps) tent
// around the point; uv in the map, depth the point's. sun_shadow_map_filter_scale 1.5 is not applied: the editor's
// maps have their own texel sizes.
float shadowPcf3(Texture2D map, float2 uv, float depth) {
    float2 texel = uv * 4096 + 0.5;
    float2 base = (floor(texel) - 0.5) / 4096.0;
    float2 fraction = texel - floor(texel);
    float2 weight0 = 3 - 2 * fraction, weight1 = 1 + 2 * fraction;
    float2 offset0 = ((2 - fraction) / weight0 - 1) / 4096.0, offset1 = (fraction / weight1 + 1) / 4096.0;
    float sum = weight0.x * weight0.y * map.SampleCmpLevelZero(sCmp, base + float2(offset0.x, offset0.y), depth)
                + weight1.x * weight0.y * map.SampleCmpLevelZero(sCmp, base + float2(offset1.x, offset0.y), depth)
                + weight0.x * weight1.y * map.SampleCmpLevelZero(sCmp, base + float2(offset0.x, offset1.y), depth)
                + weight1.x * weight1.y * map.SampleCmpLevelZero(sCmp, base + float2(offset1.x, offset1.y), depth);
    return sum / 16;
}
float shadowPcf5(Texture2D map, float2 uv, float depth) {
    float2 texel = uv * 4096 + 0.5;
    float2 base = (floor(texel) - 0.5) / 4096.0;
    float2 fraction = texel - floor(texel);
    float2 weights[3] = {4 - 3 * fraction, float2(7, 7), 1 + 3 * fraction};
    float2 offsets[3] = {(3 - 2 * fraction) / weights[0] - 2, (3 + fraction) / 7, fraction / weights[2] + 2};
    float sum = 0;
    [unroll] for (int row = 0; row < 3; row++)
        [unroll] for (int column = 0; column < 3; column++)
            sum += weights[column].x * weights[row].y
                   * map.SampleCmpLevelZero(sCmp, base + float2(offsets[column].x, offsets[row].y) / 4096.0, depth);
    return sum / 144;
}

// Sun shadow, 1 = lit: the near map (400 m, 0.1 m texels, the 5 x 5 filter), else the far map (2 km, 0.5 m texels,
// the 3 x 3 filter). The point moves about one texel along the normal, and a small depth bias (a few cm: the maps
// span 3 / 8 km of depth) avoids self-shadowing; a larger bias hides shadows near their caster (fences, leaves).
float shadowAt(float3 worldPos, float3 normal) {
    float4 shadowPos = mul(float4(worldPos + normal * 0.08, 1), shadowVP);
    float2 uv = shadowPos.xy * float2(0.5, -0.5) + 0.5;
    if (any(uv < 0.01) || any(uv > 0.99) || shadowPos.z > 1) {
        shadowPos = mul(float4(worldPos + normal * 0.6, 1), shadowVP2);
        uv = shadowPos.xy * float2(0.5, -0.5) + 0.5;
        if (any(uv < 0) || any(uv > 1) || shadowPos.z > 1)
            return 1;
        return shadowPcf3(tShadow2, uv, shadowPos.z - 0.00004);
    }
    return shadowPcf5(tShadow, uv, shadowPos.z - 0.00002);
}

// Height fog amount (0-1): density x exp(-(height - base) / falloff), averaged along the view ray, from the
// fog start distance on.
float fogAmount(float3 worldPos) {
    float distanceInFog = max(distance(camPos.xyz, worldPos) - fogParams.z, 0);
    float falloff = max(fogParams.y, 1);
    float camHeight = max(camPos.y - fogParams.x, 0);
    float pointHeight = max(worldPos.y - fogParams.x, 0);
    // The density's average between the two heights (the exact integral; constant on a level ray).
    float averageDensity = abs(pointHeight - camHeight) < 0.01
                               ? exp(-camHeight / falloff)
                               : falloff * (exp(-camHeight / falloff) - exp(-pointHeight / falloff))
                                     / (pointHeight - camHeight);
    return 1 - exp(-distanceInFog * fogColor.w * averageDensity);
}

// A 0.47 map in the plain view: its distance fog (0.47's atmospheric_scattering_on_geometry_temporary.ps).
// apA = (mie density, base height, 1 / falloff height, mie near), apB = (mie colour, sunward amount),
// apC = (mie far, sun colour falloff, on), apD = (rayleigh density, near, far), apG = sun hue.
float3 fog047(float3 color, float3 worldPos) {
    float3 toPoint = worldPos - camPos.xyz;
    float dist = max(length(toPoint), 0.001);
    float3 view = toPoint / dist;
    float falloffScale = apA.z;
    // Rayleigh haze: grows with distance, toward the sky colour.
    float rayleigh = saturate(apD.x * pow(1 - exp(-max(dist - apD.y, 0) / max(apD.z, 1)), 1.5));
    // shortcut: the rayleigh haze a little darker than the sky, by eye
    color = lerp(color, skyTop.rgb * 0.75, rayleigh);
    // Mie fog: thinner above the base height, grows with distance; tinted toward the sun's hue sunward.
    float alpha = saturate(min(exp((camPos.y - apA.y) * -falloffScale), 1) * apA.x
                           * (1 - exp(-max(dist - apA.w, 0.001) / max(apC.x, 1))));
    if (abs(view.y) > 0.00001)
        alpha *= saturate((1 - exp(-toPoint.y * falloffScale)) / (view.y * falloffScale));
    float3 fogTint = lerp(apB.rgb, apG.rgb * apB.w, pow(max(dot(view, sunDir.xyz), 0), apC.y));
    return lerp(color, fogTint, alpha);
}

// Aerial perspective of the game view (the game's sun_lighting.ps, fog variant 01101010): returns how much of
// the surface's light reaches the camera (transmittance) and gives the light the air adds on the way.
// Height fog transmittance from the camera (after fog_start_distance); in-scatter = the atmosphere's
// scattering toward the horizon in the view's azimuth x fog_tint x fog Mie phase x (1 - transmittance),
// shadowed near the camera. Like the game's compiled shader it uses exp2 (base 2).
float aerial(float3 worldPos, float shadow, out float3 inScatter) {
    float3 cam = camPos.xyz;
    float3 pointToCamera = cam - worldPos;
    float dist = sqrt(max(dot(pointToCamera, pointToCamera), 1e-4));
    float3 toCameraDir = pointToCamera / dist;
    // In shadow the in-scatter fades in with distance (squared) up to fog_shadow_distance.
    float shadowFade = min(dist / max(apC.x, 0.01), 1);
    shadowFade = shadowFade * shadowFade * (1 - shadow) + shadow;
    // Height fog: the part of the ray after fog_start_distance, its start height and its height change.
    float startFraction = min(apA.w / dist, 1);
    float startHeight = cam.y - startFraction * pointToCamera.y;
    float heightChange = (startFraction - 1) * pointToCamera.y;
    float fogLength = (1 - startFraction) * dist;
    float startDensity = exp2(max((apA.y - startHeight) * apA.z, -64)) * apA.x;
    float heightTerm = max(heightChange * apA.z, -64);
    // The density's average along the ray (a series expansion when the ray is nearly level).
    float averageFactor = abs(heightChange) > 0.01 ? (1 - exp2(-heightTerm)) / heightTerm
                                                   : 0.693147 - 0.240227 * heightTerm;
    float transmittance = max(exp2(-fogLength * startDensity * averageFactor), 0.01);
    // The atmosphere's scattering toward the horizon (Bruneton's precomputed table; km, planet radius 6360):
    // camera altitude, distance to the horizon, and the view direction turned down to the horizon.
    float altitude = max(cam.y * 0.001, 0.001);
    float radius = altitude + 6360;
    float horizonDist = sqrt(altitude * altitude + 12720 * altitude);
    float2 viewXz = -toCameraDir.y > -0.999 ? -toCameraDir.xz : float2(0, 1);
    float3 dir = normalize(
        float3(viewXz.x, -horizonDist / radius * length(viewXz) / (6360 / radius - 0.002), viewXz.y));
    float mu = dir.y;
    float nu = dot(dir, sunDir.xyz);
    float discriminant = horizonDist * horizonDist * (mu * mu - 1) + mu * mu * 40449600;
    // Table coordinate for the view's zenith angle: rays that hit the ground use the lower half.
    float tableU;
    if (mu < 0 && discriminant >= 0)
        tableU = horizonDist == altitude
                     ? 0.498047
                     : 0.5 - 0.5 * (((-radius * mu - sqrt(max(discriminant, 0))) - altitude)
                                        / (horizonDist - altitude) * 0.992188
                                    + 0.003906);
    else {
        float minDistance = 6420 - radius;
        tableU = 0.5 + 0.5 * ((-radius * mu + sqrt(max(discriminant + 766800, 0)) - minDistance)
                                  / (horizonDist + 875.671143 - minDistance) * 0.992188
                              + 0.003906);
    }
    float4 scatter = tScat.SampleLevel(sClamp, float2(tableU, horizonDist * 0.001124 + 0.007812), 0);
    // The table keeps Mie only as one number (w); rebuild its colour from Rayleigh's.
    float3 rayleighBeta = float3(0.005805, 0.013563, 0.033113);
    float3 mie = scatter.r != 0 ? scatter.w * scatter.rgb / scatter.r * rayleighBeta.r / rayleighBeta : 0;
    // Phase functions: how much light each kind of scattering sends toward the camera.
    float rayleighPhase = nu * 0.031831 + 0.089127;
    float miePhase = 0.019561 * (1 + nu * nu) / pow(1.5776 - 1.52 * nu, 1.5);
    float cosView = dot(-toCameraDir, dir);
    float fogG = apB.w;
    float fogPhase = 0.119366 * (1 - fogG * fogG) / (fogG * fogG + 2) * (1 + cosView * cosView)
                     / pow(1 + fogG * fogG - 2 * fogG * cosView, 1.5);
    inScatter = (scatter.rgb * rayleighPhase + mie * miePhase) * apB.rgb * 683 * shadowFade * fogPhase
                * (1 - transmittance);
    return transmittance;
}

// ACES filmic tone curve: HDR colour to 0-1.
float3 aces(float3 color) {
    return saturate((color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14));
}

// A normal map texel from tangent space to world: x and y in the texture's a and g channels, z rebuilt.
float3 mappedNormal(float4 texel, PixelIn input, float3 normal) {
    float2 normalXy = texel.ag * 2 - 1;
    float3 tangentNormal = float3(normalXy, sqrt(saturate(1 - dot(normalXy, normalXy))));
    // Green counts against the binormal, as in the game's g_stage_default.ps and g_stage_terrain*.ps.
    return normalize(tangentNormal.x * normalize(input.tangent) - tangentNormal.y * normalize(input.binormal)
                     + tangentNormal.z * normal);
}

// Terrain (g_stage_terrain.ps): the layers' weights are the mask's r g b a divided by their sum.
float4 terrainWeights(float2 uv) {
    float4 mask = tLayerMask.Sample(sWrap, uv);
    return mask / max(dot(mask, 1), 1e-4);
}

// Terrain colour: the four layers by their weights, then the base albedo overlaid (darkens below 0.5, lightens above).
float3 terrainAlbedo(float2 uv) {
    float4 weights = terrainWeights(uv);
    float3 layers = weights.x * tLayer0.Sample(sWrap, uv * layerTile.x).rgb
                    + weights.y * tLayer1.Sample(sWrap, uv * layerTile.y).rgb
                    + weights.z * tLayer2.Sample(sWrap, uv * layerTile.z).rgb
                    + weights.w * tLayer3.Sample(sWrap, uv * layerTile.w).rgb;
    if (mat2.y <= 0)
        return layers;
    float3 base = tLayer4.Sample(sWrap, uv * layerTile2.x).rgb;
    return base < 0.5 ? 2 * base * layers : 1 - 2 * (1 - base) * (1 - layers);
}

// Terrain normal: each layer's mapped normal by its weight, renormalized.
float3 terrainNormal(PixelIn input, float3 normal) {
    float4 weights = terrainWeights(input.uv);
    float3 blended = weights.x * mappedNormal(tLayerNormal0.Sample(sWrap, input.uv * layerTile.x), input, normal)
                     + weights.y * mappedNormal(tLayerNormal1.Sample(sWrap, input.uv * layerTile.y), input, normal)
                     + weights.z * mappedNormal(tLayerNormal2.Sample(sWrap, input.uv * layerTile.z), input, normal)
                     + weights.w * mappedNormal(tLayerNormal3.Sample(sWrap, input.uv * layerTile.w), input, normal);
    return normalize(blended);
}

// The surface colour: terrain, layered terrain, or the albedo texture with vertex blending and alpha test.
float4 albedoOf(PixelIn input) {
    if (layerTile2.w > 0)
        return float4(terrainAlbedo(input.uv), 1);
    if (layerTile2.z > 0) {
        // Layered terrain (g_stage_terrain_layered.ps): layer 0 gets what the mask leaves of 1,
        // layers 1-4 the mask's r g b a.
        float4 mask = tLayerMask.Sample(sWrap, input.uv * layerTile2.y);
        float rest = max(1 - (mask.r + mask.g + mask.b + mask.a), 0);
        float total = mask.r + mask.g + mask.b + mask.a + rest;
        float3 color = rest * tLayer0.Sample(sWrap, input.uv * layerTile.x).rgb * layerColor[0].rgb
                       + mask.r * tLayer1.Sample(sWrap, input.uv * layerTile.y).rgb * layerColor[1].rgb
                       + mask.g * tLayer2.Sample(sWrap, input.uv * layerTile.z).rgb * layerColor[2].rgb
                       + mask.b * tLayer3.Sample(sWrap, input.uv * layerTile.w).rgb * layerColor[3].rgb
                       + mask.a * tLayer4.Sample(sWrap, input.uv * layerTile2.x).rgb * layerColor[4].rgb;
        return float4(color / total, 1);
    }
    float4 albedo = tAlbedo.Sample(sWrap, input.uv);
    if (mat.y > 0) {
        // Vertex blend: the vertex colour's red mixes in the second texture.
        float blend = opts.z > 0 ? 1 - input.col.r : input.col.r;
        albedo.rgb = lerp(albedo.rgb, tBlend.Sample(sWrap, input.uv).rgb, blend);
    }
    if (mat.x >= 0)
        clip(albedo.a - mat.x);
    return albedo;
}

// The game's sun on a surface (sun_lighting.ps), before the sun's colour and shadow: its BRDF (GGX distribution,
// Smith-Schlick visibility, Schlick Fresnel; the diffuse part times 1 - Fresnel, no 1 / pi: the sun's colour has it)
// and the light leaves let through from behind. surface: smoothness, metalness.
float3 gameSun(float3 albedo, float3 normal, float3 toCamera, float translucency, float2 surface) {
    float3 diffuseColor = albedo * (1 - surface.y);
    float3 f0 = lerp(0.04, albedo, surface.y);
    float3 halfway = normalize(toCamera + sunDir.xyz);
    float ndh = saturate(dot(normal, halfway)), vdh = saturate(dot(toCamera, halfway));
    float ndl = saturate(dot(normal, sunDir.xyz)), ndv = clamp(dot(normal, toCamera), 0.0001, 1);
    float roughness = 1 - surface.x;
    float alpha = max(roughness * roughness, 0.001);
    float spread = ndh * (ndh * alpha * alpha - ndh) + 1;
    float distribution = alpha * alpha / (spread * spread);
    float k = alpha * 0.5;
    float visibility = 0.25 / ((ndl * (1 - k) + k) * (ndv * (1 - k) + k));
    float3 fresnel = f0 + (1 - f0) * pow(1 - vdh, 5);
    float3 sun = (diffuseColor * (1 - fresnel) + fresnel * (visibility * distribution)) * ndl;
    if (translucency > 0.01) {
        float3 throughDir = apD.z * normal - sunDir.xyz;
        sun += albedo * saturate(dot(normal, throughDir)) * translucency
               * (pow(saturate(dot(toCamera, throughDir)), apD.w) * apD.x + apD.y);
    }
    return sun;
}

// The game's light from the probes (environment_probe.ps): their ambient light on the diffuse colour, and their
// reflection along the dominant direction (between the normal and the mirror direction, by roughness) times the
// Fresnel colour scaled and biased by the game's dfg table (by roughness and the view angle).
float3 gameProbes(float3 albedo, float3 worldPos, float3 normal, float3 toCamera, float translucency, float2 surface) {
    float roughness = 1 - surface.x;
    float ndv = saturate(dot(normal, toCamera));
    float lean = (1 - roughness * roughness) * (sqrt(1 - roughness * roughness) + roughness * roughness);
    float3 reflectDir = normal + lean * (2 * ndv * normal - toCamera - normal);
    float3 reflection;
    float3 ambient = probeLight(worldPos, normal, translucency, reflectDir, roughness, reflection);
    float4 dfg = tDfg.SampleLevel(sClamp, float2(roughness, ndv), 0);
    float3 f0 = lerp(0.04, albedo, surface.y);
    return albedo * (1 - surface.y) * ambient + reflection * (f0 * dfg.a + dfg.g);
}

// A lit surface point, then fog and tone mapping (the unlit view: the albedo). Game lighting: the game's sun and probe
// light with its smoothness and metalness (surface); the plain view: albedo x (sun + ambient light).
// shadowNormal: the geometry's own normal, for the shadow lookup; translucency: the game lighting's leaf light.
float3 litColor(float3 albedo, float3 worldPos, float3 normal, float3 shadowNormal, float translucency,
                float2 surface) {
    if (opts.w > 0)
        return albedo;
    float shadow = (opts.y > 0 && sunDir.w > 0) ? shadowAt(worldPos, shadowNormal) : 1;
    float3 color;
    if (apC.w > 0) {
        shadow *= cloudShadow(worldPos);
        float3 toCamera = normalize(camPos.xyz - worldPos);
        color = sunColor.rgb * gameSun(albedo, normal, toCamera, translucency, surface) * shadow * sunDir.w;
        if (lighting.x > 0)
            color += gameProbes(albedo, worldPos, normal, toCamera, translucency, surface);
        color *= camPos.w;
    } else
        color = albedo * (sunColor.rgb * saturate(dot(normal, sunDir.xyz)) * shadow * sunDir.w + shIrr(normal))
                * camPos.w;
    // Fog: the game view's aerial perspective (View > fog switches it), 0.47 map fog, or height fog.
    if (apC.w > 0) {
        if (fogColor.w != 0) {
            float3 inScatter;
            float transmittance = aerial(worldPos, shadow, inScatter);
            color = color * transmittance + inScatter * camPos.w;
        }
    } else if (apC.z > 0)
        color = fog047(color, worldPos);
    else
        color = lerp(color, fogColor.rgb, fogAmount(worldPos));
    // The game view stays linear HDR (tone mapped later); the plain view is tone mapped here.
    if (fogParams.w < 0.5)
        color = aces(color);
    return color;
}

// Model pixel: the lit albedo; also the unlit and debug views.
float4 ps_main(PixelIn input, bool front : SV_IsFrontFace) : SV_Target {
    float4 albedo = albedoOf(input);
    albedo.rgb *= albedoColor.rgb;
    float3 normal = normalize(input.normal);
    if (!front)
        normal = -normal;
    if (opts.x > 0 && mat.z > 0)
        normal = layerTile2.w > 0 ? terrainNormal(input, normal)
                                  : mappedNormal(tNormal.Sample(sWrap, input.uv), input, normal);
    float3 shadowNormal = normalize(front ? input.normal : -input.normal);
    if (opts.w > 1.5) {
        // Debug view: shadow, shadow-map depth bands and sun angle as red, green and blue.
        float4 shadowPos = mul(float4(input.worldPos, 1), shadowVP);
        return float4(shadowAt(input.worldPos, shadowNormal), frac(shadowPos.z * 50),
                      saturate(dot(normal, sunDir.xyz)), 1);
    }
    float translucency = apC.w > 0 && mat2.x > 0 ? tTrans.Sample(sWrap, input.uv).r : 0;
    float2 smoothMetal = surface.xz;
    if (apC.w > 0)
        smoothMetal += surface.yw * float2(tSmoothness.Sample(sWrap, input.uv).g, tMetalness.Sample(sWrap, input.uv).g);
    float3 color = litColor(albedo.rgb, input.worldPos, normal, shadowNormal, translucency, smoothMetal);
    // Multiply decal: white where the decal is transparent.
    if (mat.w > 1.5)
        return float4(lerp(1, albedo.rgb, saturate(albedo.a * albedoColor.a)), 1);
    return float4(lerp(color, tint.rgb, tint.a), mat.w > 0 ? saturate(albedo.a * albedoColor.a) : 1);
}

struct SkyVertexOut {
    float4 pos : SV_Position;
    float2 ndc : TEXCOORD0;
};

// Full-screen triangle for the sky at the far plane, from the vertex index alone.
SkyVertexOut vs_sky(uint vertexId : SV_VertexID) {
    float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    SkyVertexOut output;
    output.pos = float4(corner * float2(2, -2) + float2(-1, 1), 1, 1);
    output.ndc = output.pos.xy;
    return output;
}

// Plain sky: from the fog colour at the horizon to skyTop overhead, by the view direction's height.
float4 ps_sky(SkyVertexOut input) : SV_Target {
    float4 farPoint = mul(float4(input.ndc, 1, 1), invViewProj);
    float3 viewDir = normalize(farPoint.xyz / farPoint.w - camPos.xyz);
    float3 sky = lerp(fogColor.rgb, skyTop.rgb, sqrt(saturate(viewDir.y)));
    return float4(fogParams.w < 0.5 ? aces(sky) : sky, 1);
}

// Shadow casters: alpha test at full resolution (the shadow map's own mip level averages leaf cards away).
void ps_shadow(PixelIn input) {
    if (mat.x >= 0)
        clip(tAlbedo.SampleLevel(sWrap, input.uv, 0).a - mat.x);
}

struct LineVertexIn {
    float3 pos : POSITION;
    float4 col : COLOR;
};
struct LineVertexOut {
    float4 pos : SV_Position;
    float4 col : COLOR;
};

LineVertexOut vs_line(LineVertexIn input) {
    LineVertexOut output;
    output.pos = mul(float4(input.pos, 1), viewProj);
    output.col = input.col;
    return output;
}

float4 ps_line(LineVertexOut input) : SV_Target {
    return input.col;
}
)";

// extra: more HLSL after the scene shaders (another pass's, sharing the scene's constants, lighting and fog);
// shows the error and exits when it fails.
ID3DBlob* compile_scene_shader(const char* extra, const char* entry, const char* target) {
    std::string source = std::string(kShader) + extra;
    ID3DBlob *code = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(source.c_str(), source.size(), "VostokEditor", nullptr, nullptr, entry, target,
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err))) {
        MessageBoxA(nullptr, err ? (const char*)err->GetBufferPointer() : "shader compile failed", "Vostok Editor",
                    MB_OK);
        ExitProcess(1);
    }
    release(err);
    return code;
}

static ID3D11ShaderResourceView* solid_texture(Renderer& renderer, uint32_t rgba) {
    D3D11_TEXTURE2D_DESC td{
        1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA sd{&rgba, 4, 0};
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    renderer.dev->CreateTexture2D(&td, &sd, &texture);
    renderer.dev->CreateShaderResourceView(texture, nullptr, &view);
    release(texture);
    return view;
}

bool create_targets(Renderer& renderer) {
    ID3D11Texture2D* backBuffer = nullptr;
    if (FAILED(renderer.swap->GetBuffer(0, IID_PPV_ARGS(&backBuffer))))
        return false;
    D3D11_RENDER_TARGET_VIEW_DESC srgbDesc{};
    srgbDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    srgbDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    bool made = SUCCEEDED(renderer.dev->CreateRenderTargetView(backBuffer, nullptr, &renderer.rtv)) &&
                SUCCEEDED(renderer.dev->CreateRenderTargetView(backBuffer, &srgbDesc, &renderer.rtvSrgb));
    release(backBuffer);
    renderer.depth = create_scene_depth(renderer, renderer.width, renderer.height);
    if (made && renderer.depth.dsv)
        return true;
    release_targets(renderer);
    return false;
}
void release_targets(Renderer& renderer) {
    release(renderer.rtv);
    release(renderer.rtvSrgb);
    release_scene_depth(renderer.depth);
}

// Typeless, so it can be both a depth target and a texture.
SceneDepth create_scene_depth(const Renderer& renderer, UINT width, UINT height) {
    SceneDepth depth;
    D3D11_TEXTURE2D_DESC textureDesc{width,
                                     height,
                                     1,
                                     1,
                                     DXGI_FORMAT_R32G8X24_TYPELESS,
                                     {1, 0},
                                     D3D11_USAGE_DEFAULT,
                                     D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE,
                                     0,
                                     0};
    renderer.dev->CreateTexture2D(&textureDesc, nullptr, &depth.texture);
    D3D11_DEPTH_STENCIL_VIEW_DESC viewDesc{};
    viewDesc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    viewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    renderer.dev->CreateDepthStencilView(depth.texture, &viewDesc, &depth.dsv);
    viewDesc.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
    renderer.dev->CreateDepthStencilView(depth.texture, &viewDesc, &depth.readOnly);
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    renderer.dev->CreateShaderResourceView(depth.texture, &srvDesc, &depth.srv);
    return depth;
}
void release_scene_depth(SceneDepth& depth) {
    release(depth.srv);
    release(depth.readOnly);
    release(depth.dsv);
    release(depth.texture);
}

static void create_shaders(Renderer& renderer) {
    ID3DBlob* vs = compile_scene_shader("", "vs_main", "vs_5_0");
    renderer.dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &renderer.vs);
    D3D11_INPUT_ELEMENT_DESC modelLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TANGENT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BINORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    renderer.dev->CreateInputLayout(modelLayout, 6, vs->GetBufferPointer(), vs->GetBufferSize(), &renderer.layout);
    release(vs);
    ID3DBlob* ps = compile_scene_shader("", "ps_main", "ps_5_0");
    renderer.dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &renderer.ps);
    release(ps);
    ps = compile_scene_shader("", "ps_shadow", "ps_5_0");
    renderer.dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &renderer.shadowPs);
    release(ps);
    vs = compile_scene_shader("", "vs_line", "vs_5_0");
    renderer.dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &renderer.lineVs);
    D3D11_INPUT_ELEMENT_DESC lineLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    renderer.dev->CreateInputLayout(lineLayout, 2, vs->GetBufferPointer(), vs->GetBufferSize(), &renderer.lineLayout);
    release(vs);
    ps = compile_scene_shader("", "ps_line", "ps_5_0");
    renderer.dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &renderer.linePs);
    release(ps);
}

static void create_buffers_and_samplers(Renderer& renderer) {
    D3D11_BUFFER_DESC bufferDesc{
        sizeof(FrameCB), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    renderer.dev->CreateBuffer(&bufferDesc, nullptr, &renderer.cbFrame);
    bufferDesc.ByteWidth = sizeof(ObjectCB);
    renderer.dev->CreateBuffer(&bufferDesc, nullptr, &renderer.cbObject);
    D3D11_SAMPLER_DESC samplerDesc{};
    samplerDesc.Filter = D3D11_FILTER_ANISOTROPIC;
    samplerDesc.MaxAnisotropy = 8;
    samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
    renderer.dev->CreateSamplerState(&samplerDesc, &renderer.sWrap);
    samplerDesc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    samplerDesc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    renderer.dev->CreateSamplerState(&samplerDesc, &renderer.sCmp);
}

static void create_rasterizer_states(Renderer& renderer) {
    D3D11_RASTERIZER_DESC rasterDesc{};
    rasterDesc.FillMode = D3D11_FILL_SOLID;
    rasterDesc.CullMode = D3D11_CULL_BACK;
    rasterDesc.DepthClipEnable = TRUE;
    renderer.dev->CreateRasterizerState(&rasterDesc, &renderer.rsBack);
    rasterDesc.CullMode = D3D11_CULL_FRONT;
    renderer.dev->CreateRasterizerState(&rasterDesc, &renderer.rsFront);
    rasterDesc.CullMode = D3D11_CULL_NONE;
    renderer.dev->CreateRasterizerState(&rasterDesc, &renderer.rsNone);
    rasterDesc.DepthBias = -64;
    rasterDesc.SlopeScaledDepthBias = -1.0f;
    renderer.dev->CreateRasterizerState(&rasterDesc, &renderer.rsDecal);
    // Clamped: a larger slope bias pushed leaf cards and fence boards ~1 m back (no self-shadowing in tree crowns,
    // no fence shadows); 3e-5 of the 3 / 8 km depth ranges = 9 / 24 cm at most.
    rasterDesc.DepthBias = 100;
    rasterDesc.SlopeScaledDepthBias = 1.0f;
    rasterDesc.DepthBiasClamp = 0.00003f;
    rasterDesc.DepthClipEnable = FALSE;
    renderer.dev->CreateRasterizerState(&rasterDesc, &renderer.rsShadowNone);
    rasterDesc.CullMode = D3D11_CULL_BACK;
    renderer.dev->CreateRasterizerState(&rasterDesc, &renderer.rsShadow);
}

static void create_depth_and_blend_states(Renderer& renderer) {
    D3D11_DEPTH_STENCIL_DESC depthDesc{};
    depthDesc.DepthEnable = TRUE;
    depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depthDesc.DepthFunc = D3D11_COMPARISON_LESS;
    renderer.dev->CreateDepthStencilState(&depthDesc, &renderer.dsLess);
    depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    renderer.dev->CreateDepthStencilState(&depthDesc, &renderer.dsLines);
    D3D11_BLEND_DESC blendDesc{};
    auto& target = blendDesc.RenderTarget[0];
    target.BlendEnable = TRUE;
    target.SrcBlend = D3D11_BLEND_SRC_ALPHA;
    target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    target.BlendOp = D3D11_BLEND_OP_ADD;
    target.SrcBlendAlpha = D3D11_BLEND_ZERO;
    target.DestBlendAlpha = D3D11_BLEND_ONE;
    target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    renderer.dev->CreateBlendState(&blendDesc, &renderer.bsAlpha);
    target.SrcBlend = D3D11_BLEND_DEST_COLOR;
    target.DestBlend = D3D11_BLEND_ZERO;
    renderer.dev->CreateBlendState(&blendDesc, &renderer.bsMul);
}

static void create_sky_shaders(Renderer& renderer) {
    ID3DBlob* vs = compile_scene_shader("", "vs_sky", "vs_5_0");
    renderer.dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &renderer.skyVs);
    release(vs);
    ID3DBlob* ps = compile_scene_shader("", "ps_sky", "ps_5_0");
    renderer.dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &renderer.skyPs);
    release(ps);
}

static void create_shadow_maps(Renderer& renderer) {
    D3D11_TEXTURE2D_DESC shadowDesc{SHADOW,
                                    SHADOW,
                                    1,
                                    1,
                                    DXGI_FORMAT_R32_TYPELESS,
                                    {1, 0},
                                    D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE,
                                    0,
                                    0};
    renderer.dev->CreateTexture2D(&shadowDesc, nullptr, &renderer.shadowTex);
    D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    renderer.dev->CreateDepthStencilView(renderer.shadowTex, &dsvDesc, &renderer.shadowDsv);
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    renderer.dev->CreateShaderResourceView(renderer.shadowTex, &srvDesc, &renderer.shadowSrv);
    renderer.dev->CreateTexture2D(&shadowDesc, nullptr, &renderer.shadowTex2);
    renderer.dev->CreateDepthStencilView(renderer.shadowTex2, &dsvDesc, &renderer.shadowDsv2);
    renderer.dev->CreateShaderResourceView(renderer.shadowTex2, &srvDesc, &renderer.shadowSrv2);
}

bool init_d3d(Renderer& renderer, HWND hwnd, const fs::path& debugLog) {
    DXGI_SWAP_CHAIN_DESC swapDesc{};
    swapDesc.BufferCount = 2;
    swapDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.OutputWindow = hwnd;
    swapDesc.SampleDesc.Count = 1;
    swapDesc.Windowed = TRUE;
    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    RECT clientRect;
    GetClientRect(hwnd, &clientRect);
    renderer.width = std::max<UINT>(1, clientRect.right - clientRect.left);
    renderer.height = std::max<UINT>(1, clientRect.bottom - clientRect.top);
    swapDesc.BufferDesc.Width = renderer.width;
    swapDesc.BufferDesc.Height = renderer.height;
    D3D_FEATURE_LEVEL featureLevel, want[] = {D3D_FEATURE_LEVEL_11_0};
    auto create = [&](UINT flags) {
        return D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, want, 1,
                                             D3D11_SDK_VERSION, &swapDesc, &renderer.swap, &renderer.dev,
                                             &featureLevel, &renderer.ctx);
    };
    bool debugDevice = !debugLog.empty() && SUCCEEDED(create(D3D11_CREATE_DEVICE_DEBUG));
    if (debugDevice)
        d3d_debug_start(renderer.dev, debugLog);
    else if (FAILED(create(0)))
        return false;
    // Without the Graphics Tools the debug device fails (DXGI_ERROR_SDK_COMPONENT_MISSING).
    if (!debugLog.empty() && !debugDevice)
        d3d_debug_unavailable(debugLog);
    if (!create_targets(renderer))
        return false;
    create_shaders(renderer);
    create_buffers_and_samplers(renderer);
    create_rasterizer_states(renderer);
    create_depth_and_blend_states(renderer);
    create_sky_shaders(renderer);
    create_shadow_maps(renderer);
    renderer.white = solid_texture(renderer, 0xffffffff);
    renderer.flatNormal = solid_texture(renderer, 0x80008000);  // .ag = 0.5: flat
    return true;
}
