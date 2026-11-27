// The 0.69d sun shadow mask, reconstructed from its bytecode (build.py checks the STYLE_047 == 0 build against all 12
// shipped variants). FILTER 0 = 1 tap, 1 = 3x3 PCF (4 taps), 2 = 5x5 (9 taps); DISCARD drops pixels that are not
// fully shadowed; BIAS: depth bias -0.001; FOREGROUND: the first-person camera's frustum corners.
// STYLE_047 == 1: 0.47's Poisson disc filter; its radius comes per map through the wind direction's y component
// (maps.py writes it; 0 = 0.69's own filter).

cbuffer per_camera_constants : register(b1)
{
	float4 m_V[4];
	float4 m_V_inverted[4];         // here: rows 0..2 = view -> shadow map (xy uv, z depth)
	float4 m_P[4];
	float4 m_VP[4];                 // here: [0].y texel size, [0].z map size, [1].y / .z light / normal bias, [2].xyz -sun dir
	float4 m_camera_position;
};

cbuffer per_frame_constants : register(b0)
{
	float4 m_resolution_and_inverse_resolution;
	float4 m_scaled_resolution_and_inverse_resolution;
	float4 m_particle_scaled_resolution_and_inverse_resolution;
	float4 m_near_far_plane_and_inverse_near_far_plane;
	float4 m_deprojection_coefficients;
	float4 m_view_frustum_corner_time;
	float4 m_foreground_view_frustum_corner_gamma_correction_factor;
	float4 m_wind_direction_strength;
	float4 m_grass_bend_sway_amount;
};

sampler s_accumulator_sampler : register(s2);
SamplerComparisonState s_shadow_map_sampler : register(s6);
Texture2D t_depth_rt : register(t2);
Texture2D t_sun_shadow_cascade : register(t4);
Texture2D t_face_normals : register(t5);

#ifndef STYLE_047
#define STYLE_047 0
#endif
#define STYLE_047_RADIUS_UNIT 0.001

float tap(float2 uv, float z) { return t_sun_shadow_cascade.SampleCmpLevelZero(s_shadow_map_sampler, uv, z); }

#if STYLE_047
static const float2 poisson16[16] = {
	float2(-0.942016, -0.399062), float2(0.945586, -0.768907), float2(-0.094184, -0.929389), float2(0.344959, 0.293878),
	float2(-0.915886, 0.457714), float2(-0.815442, -0.879125), float2(-0.382775, 0.276768), float2(0.974844, 0.756484),
	float2(0.443233, -0.975116), float2(0.537430, -0.473734), float2(-0.264969, -0.418930), float2(0.791975, 0.190902),
	float2(-0.241888, 0.997065), float2(-0.814100, 0.914376), float2(0.199841, 0.786414), float2(0.143832, -0.141008) };

float style_047_radius()
{
	float h = length(m_wind_direction_strength.xz);
	return h > 0 ? m_wind_direction_strength.y / h / STYLE_047_RADIUS_UNIT : 0;
}

float style_047_shadow(float3 s, float radius, uniform int taps)
{
	float2 q = s.xy * 4;
	float2 f = frac(abs(q));
	f = q >= -q ? f : -f;
	float2 e = exp2((f * 0.25 + 3) * float2(3.203671, 2.832576));
	float a = frac(e.x * e.y) - 0.5;            // per-pixel rotation, as 0.47
	float sn, cs; sincos(a, sn, cs);
	float sum = 0;
	[unroll] for (int i = 0; i < taps; i++) {
		float2 p = poisson16[i];
		float2 r = float2(p.x * cs + p.y * sn, -p.x * sn + p.y * cs);
		sum += tap((radius * 4 * r + 1) * 0.000488 + s.xy, s.z);
	}
	return sum / taps;
}
#endif

float4 result(float lit)
{
#if DISCARD
	if (0.01 - lit < 0) discard;
#endif
	return float4(lit, 0, 0, 0);
}

float4 main(float4 position : SV_Position) : SV_Target
{
	float2 pix = position.xy * m_scaled_resolution_and_inverse_resolution.zw;
	float2 uv = pix * m_grass_bend_sway_amount.zw;
#if FOREGROUND
	float4 corner = m_foreground_view_frustum_corner_gamma_correction_factor;
#else
	float4 corner = m_view_frustum_corner_time;
#endif
	float3 ray = float3((1 - 2 * pix) * corner.xy, corner.z) / corner.z;
	float3 n = normalize(t_face_normals.SampleLevel(s_accumulator_sampler, uv, 0).xyz * 2 - 1);
	float depth = t_depth_rt.SampleLevel(s_accumulator_sampler, uv, 0).x;
	float ndl = saturate(dot(n, -m_VP[2].xyz));
	float sn = sqrt(1 - ndl * ndl);
	float slope = min(sn / ndl, 2);
	float normal_offset = sn * m_VP[1].z;
	float light_offset = (ndl > 0.01 ? slope : 0) * m_VP[1].y;
	float3 pos = depth * ray + light_offset * -m_VP[2].xyz;
	pos = normal_offset * n + pos;
	float3 s = float3(dot(float4(pos, 1), m_V_inverted[0]), dot(float4(pos, 1), m_V_inverted[1]), dot(float4(pos, 1), m_V_inverted[2]));
#if BIAS
	s.z -= 0.001;
#endif

#if STYLE_047 && FILTER > 0
	float radius = style_047_radius();
	if (radius > 0) return result(style_047_shadow(s, radius, FILTER == 2 ? 16 : 8));
#endif

#if FILTER == 0
	return result(t_sun_shadow_cascade.SampleCmpLevelZero(s_shadow_map_sampler, s.xy, s.z, int2(0, 0)));
#else
	float2 t = s.xy * m_VP[0].z + 0.5;
	float2 base = floor(t);
	float2 st = t - base;
	base = (base - 0.5) * m_VP[0].y;
	float inv = m_VP[0].y;
#if FILTER == 1
	float2 w0 = 3 - 2 * st, w1 = 1 + 2 * st;
	float2 o0 = (2 - st) / w0 - 1, o1 = st / w1 + 1;
	float sum = w0.x * w0.y * tap(base + float2(o0.x, o0.y) * inv, s.z)
	          + w1.x * w0.y * tap(base + float2(o1.x, o0.y) * inv, s.z)
	          + w0.x * w1.y * tap(base + float2(o0.x, o1.y) * inv, s.z)
	          + w1.x * w1.y * tap(base + float2(o1.x, o1.y) * inv, s.z);
	return result(sum * 0.0625);
#else
	float2 w0 = 4 - 3 * st, w2 = 1 + 3 * st;
	const float w1 = 7;
	float2 o0 = (3 - 2 * st) / w0 - 2, o1 = (3 + st) / w1, o2 = st / w2 + 2;
	float sum = 0;
	sum += w0.x * w0.y * tap(base + float2(o0.x, o0.y) * inv, s.z);
	sum += w1 * w0.y * tap(base + float2(o1.x, o0.y) * inv, s.z);
	sum += w2.x * w0.y * tap(base + float2(o2.x, o0.y) * inv, s.z);
	sum += w0.x * w1 * tap(base + float2(o0.x, o1.y) * inv, s.z);
	sum += w1 * w1 * tap(base + float2(o1.x, o1.y) * inv, s.z);
	sum += w2.x * w1 * tap(base + float2(o2.x, o1.y) * inv, s.z);
	sum += w0.x * w2.y * tap(base + float2(o0.x, o2.y) * inv, s.z);
	sum += w1 * w2.y * tap(base + float2(o1.x, o2.y) * inv, s.z);
	sum += w2.x * w2.y * tap(base + float2(o2.x, o2.y) * inv, s.z);
	return result(sum * 0.006944);
#endif
#endif
}
