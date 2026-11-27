// The 0.69d final post-process, reconstructed from its bytecode and recompiled with the same compiler
// (d3dcompiler_43); build.py checks that the STYLE_047 == 0 build gives the shipped instructions for all 12 variants.
// Variant name digits, left to right: unused (byte-identical copies), COLOR_GRADING, DEBUG_CURVE, LENS_DIRT (only
// with BLOOM), BLOOM.
// STYLE_047 == 1 adds 0.47b2's final pass: blueshift, the per-level 16^3 colour grading LUT (applied in sRGB) and its
// vignette; STYLE_047_CURVE == 1 also swaps 0.69's filmic curve for 0.47's exponential one.

cbuffer per_material_constants : register(b4)
{
	float4 m_material_parameters_0;     // filmic: pow(x, x) / (pow(x, y) * z + w)
	float4 m_material_parameters_1;     // x grain, yzw bloom tint
	float4 m_material_parameters_2;     // x lens dirt, y debug curve on, z shadows max, w highlights min
	float4 m_material_parameters_3;     // xyz white balance row 0, w shadows saturation r
	float4 m_material_parameters_4;     // xyz white balance row 1, w shadows saturation g
	float4 m_material_parameters_5;     // xyz white balance row 2, w shadows saturation b
	float4 m_material_parameters_6;     // xyz shadows contrast, w shadows gamma r
	float4 m_material_parameters_7;     // xyz shadows gain, w shadows gamma g
	float4 m_material_parameters_8;     // x/y/z offset shadows/midtones/highlights, w shadows gamma b
	float4 m_material_parameters_9;     // xyz midtones saturation, w midtones contrast r
	float4 m_material_parameters_10;    // xyz midtones gamma, w midtones contrast g
	float4 m_material_parameters_11;    // xyz midtones gain, w midtones contrast b
	float4 m_material_parameters_12;    // xyz highlights saturation, w white balance on
	float4 m_material_parameters_13;    // xyz highlights contrast, w colour grading on
	float4 m_material_parameters_14;    // xyz highlights gamma, w vignette
	float4 m_material_parameters_15;    // xyz highlights gain, w chromatic aberration
	float4 m_material_parameters_16;    // x invert
};

cbuffer per_frame_constants : register(b0)
{
	float4 m_resolution_and_inverse_resolution;
	float4 m_scaled_resolution_and_inverse_resolution;
	float4 m_particle_scaled_resolution_and_inverse_resolution;
	float4 m_near_far_plane_and_inverse_near_far_plane;
	float4 m_deprojection_coefficients;
	float4 m_view_frustum_corner_time;                                  // w: time (grain seed)
	float4 m_foreground_view_frustum_corner_gamma_correction_factor;    // w: user gamma
	float4 m_wind_direction_strength;
	float4 m_grass_bend_sway_amount;                                    // zw: uv scale of the scene target
};

sampler s_texture_sampler : register(s0);
sampler s_low_res_accumulator_sampler : register(s5);
Texture2D t_scene_luminance : register(t0);
Texture2D t_bloom_d2 : register(t2);
Texture2D t_lens_dirt : register(t3);

#ifndef STYLE_047
#define STYLE_047 0
#endif
#if STYLE_047
#include "bake_params.h"     // written by build.py: LUT (icb), blueshift, vignette power, switches
#endif
#define STYLE_047_MIX 1

float3 grade(float3 c, float lum, float3 sat, float3 contrast, float3 gamma, float3 gain, float offset)
{
	c = max(sat * (c - lum) + lum, 0) * 5.555555;
	c = pow(pow(c, contrast) * 0.18, gamma);
	return c * gain + offset;
}

float4 main(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
	float2 uv = texcoord * m_grass_bend_sway_amount.zw;
	float2 centered = texcoord * m_grass_bend_sway_amount.zw - 0.5;
	float r2 = dot(centered, centered);
	float r = sqrt(r2);
	float aberration = m_material_parameters_15.w;
	float4 ab_uv = centered.xyxy / (r2 * r * aberration * float4(1.47, 1.47, 0.848, 0.848) + 1) + 0.5;
	float red = t_scene_luminance.SampleLevel(s_low_res_accumulator_sampler, ab_uv.xy, 0).x;
	float green = t_scene_luminance.SampleLevel(s_low_res_accumulator_sampler, ab_uv.zw, 0).y;
	float3 color = float3(red, green, t_scene_luminance.SampleLevel(s_low_res_accumulator_sampler, uv, 0).z);

	float2 v = centered * m_material_parameters_14.w;
	float vignette = 1 / (dot(v, v) + 1);
	vignette *= vignette;
#if STYLE_047 && STYLE_047_VIGNETTE
	vignette = 1;
#endif

	float4 n = frac(sin(frac(m_view_frustum_corner_time.w) * float4(6.385596, 10.034508, 11.858964, 15.507876) + dot(uv, float2(12.9898, 78.233))) * 43758.546875);
	float noise = frac(dot(n, float4(456.109985, 894.349487, 116.449997, 47.5648)));
	color = color * vignette + (frac(noise) - 0.5) * m_material_parameters_1.x;

#ifdef BLOOM
	float dirt = r <= 0.571429 ? r * 1.75 : max(2 - r * 1.75, 0);
	dirt *= dirt; dirt *= dirt; dirt *= dirt;
	dirt *= m_material_parameters_2.x;
	float3 bloom = t_bloom_d2.SampleLevel(s_low_res_accumulator_sampler, uv, 0).xyz;
#ifdef LENS_DIRT
	color += bloom * (dirt * t_lens_dirt.SampleLevel(s_texture_sampler, texcoord, 0).xyz + m_material_parameters_1.yzw);
#else
	color += bloom * m_material_parameters_1.yzw;
#endif
#endif

#if defined(COLOR_GRADING) && !(STYLE_047 && STYLE_047_DROP_069_GRADING)
	[branch] if (m_material_parameters_12.w > 0.5)
		color = float3(dot(m_material_parameters_3.xyz, color), dot(m_material_parameters_4.xyz, color), dot(m_material_parameters_5.xyz, color));
	if (m_material_parameters_13.w > 0.5) {
		float3 ap1 = float3(dot(float3(0.613191, 0.339512, 0.047366), color), dot(float3(0.070207, 0.916336, 0.013450), color), dot(float3(0.020619, 0.109567, 0.869607), color));
		float lum = dot(ap1, float3(0.272229, 0.674082, 0.053690));
		float3 shadows = grade(ap1, lum, float3(m_material_parameters_3.w, m_material_parameters_4.w, m_material_parameters_5.w), m_material_parameters_6.xyz,
			float3(m_material_parameters_6.w, m_material_parameters_7.w, m_material_parameters_8.w), m_material_parameters_7.xyz, m_material_parameters_8.x);
		float w_shadows = 1 - smoothstep(0, m_material_parameters_2.z, lum);
		float3 highlights = grade(ap1, lum, m_material_parameters_12.xyz, m_material_parameters_13.xyz, m_material_parameters_14.xyz, m_material_parameters_15.xyz, m_material_parameters_8.z);
		float w_highlights = smoothstep(m_material_parameters_2.w, 1, lum);
		float3 midtones = grade(ap1, lum, m_material_parameters_9.xyz, float3(m_material_parameters_9.w, m_material_parameters_10.w, m_material_parameters_11.w),
			m_material_parameters_10.xyz, m_material_parameters_11.xyz, m_material_parameters_8.y);
		ap1 = shadows * w_shadows + highlights * w_highlights + midtones * (1 - w_shadows - w_highlights);
		color = float3(dot(float3(1.699520, -0.621791, -0.083258), ap1), dot(float3(-0.129817, 1.140800, -0.010549), ap1), dot(float3(-0.011258, -0.128969, 1.152970), ap1));
	}
#endif

	float3 result;
#ifdef DEBUG_CURVE
	if (m_material_parameters_2.y > 0.5 && uv.x > 0.55 && uv.y < 0.4) {
		float ev = ((m_grass_bend_sway_amount.z * texcoord.x - 0.55) * 8.888889 - 2) * 3.321928;
		float2 p = exp2(ev * m_material_parameters_0.xy);
		float2 target = float2(1.1, 0.1) - uv.y * 2.75;
		float2 d = float2(p.x / (p.y * m_material_parameters_0.z + m_material_parameters_0.w), exp2(ev)) - target.x;
		float line_ = 1 - smoothstep(0, 1, saturate((abs(d.x) - 0.0025) * 400));
		bool axis = abs(target.y) < 0.0025 || abs(d.y) < 0.0025;
		result = line_ * (axis ? float3(0, 1, 1) : float3(1, 1, 1)) + (axis ? float3(1, 0, 0) : float3(0, 0, 0));
	}
	else
#endif
	{
#if STYLE_047 && STYLE_047_CURVE
		result = style_047_curve(color);
#else
		result = pow(color, m_material_parameters_0.x) / (pow(color, m_material_parameters_0.y) * m_material_parameters_0.z + m_material_parameters_0.w);
#endif
#if STYLE_047
		result = lerp(result, style_047_display(result, uv), STYLE_047_MIX);
#endif
		result = max(pow(abs(result), 1 / (m_foreground_view_frustum_corner_gamma_correction_factor.w * 2.4)) * 1.055 - 0.055, 0);
#if STYLE_047
		result = lerp(result, style_047_lut(result, uv), STYLE_047_MIX);
#endif
		result += noise * 0.003922;
	}
	return float4(m_material_parameters_16.x > 0 ? m_material_parameters_16.x * (1 - result) + result : result, 0);
}
