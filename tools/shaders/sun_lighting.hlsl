// The 0.69d sun lighting pass, reconstructed from its bytecode (build.py checks the STYLE_047 == 0 build against all 4
// shipped variants). SM5: shader model 5, the fog variant then uses dual-source blending (o1 = fog transmittance);
// FOG: with fog / aerial perspective.
// G-buffer: t0 albedo (sRGB encoded) + translucency, t1 normal (octahedral) + smoothness + metalness, t2 linear depth.
// cb4[0] = (0.0018 air_turbidity, air_density, 0.001 fog_density, fog_base_height), [1] = (fog_tint,
// fog_mie_phase_function_g), [2] = (0.004625 sun_disk_radius_scale, exposure, 1 / fog_falloff_height,
// fog_start_distance), [3] = translucency (dir_scale, amb_scale, normal_distortion, dir_power), [4].x =
// fog_shadow_distance. cb5[0] = sun_tint x sun_intensity_r2 / pi, cb5[2] = the light's travel direction.
// STYLE_047 == 1 (fog variants): fog_mie_phase_function_g >= 2 switches to 0.47's distance fog (a negative fog_density
// would make the game draw no fog at all). Then fog_density = density, fog_tint = fog colour at EV 11 (linear),
// fog_start_distance = near, fog_shadow_distance = far (e-folding distance), fog_base_height / fog_falloff_height =
// 0.47's, fog_mie_phase_function_g = 2 + half the sunward tint (0.47 mie_fog_bias x max(sun_color) / max(fog colour)).
// shortcut: 0.47's second ("rayleigh") layer is merged into these by the porting tool, and
// mie_fog_sun_color_falloff is taken as 1 (28 of 33 0.47 maps); exact needs more constants than this pass gets.
#define STYLE_047_EXPOSURE_REF 2457.6    // 1.2 x 2^11: fog_tint is in exposed units at EV 11 and follows the exposure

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

cbuffer per_camera_constants : register(b1)
{
	float4 m_V[4];
	float4 m_V_inverted[4];
	float4 m_P[4];
	float4 m_VP[4];
	float4 m_camera_position;
};

cbuffer per_material_constants : register(b4)
{
	float4 m_material_parameters_0;
	float4 m_material_parameters_1;
	float4 m_material_parameters_2;
	float4 m_material_parameters_3;
	float4 m_material_parameters_4;
	float4 m_material_parameters_5;
	float4 m_material_parameters_6;
	float4 m_material_parameters_7;
	float4 m_material_parameters_8;
	float4 m_material_parameters_9;
	float4 m_material_parameters_10;
	float4 m_material_parameters_11;
	float4 m_material_parameters_12;
	float4 m_material_parameters_13;
	float4 m_material_parameters_14;
	float4 m_material_parameters_15;
	float4 m_material_parameters_16;
};

cbuffer per_light_constants : register(b5)
{
	float4 m_color_intensity_attenuation;
	float4 m_position_and_range;
	float4 m_direction_spot_attenuation;
	float4 m_spot_light_angle_parameters;
	float4 m_diffuse_specular_factors;
};

sampler s_accumulator_sampler : register(s2);
sampler s_low_res_accumulator_sampler : register(s5);
Texture2D t_albedo_translucency_rt : register(t0);
Texture2D t_normals_smoothness_metalness_rt : register(t1);
Texture2D t_depth_rt : register(t2);
Texture2D t_shadow_mask : register(t4);
Texture2D t_transmittance : register(t5);
Texture2D t_scattering : register(t6);

#ifndef STYLE_047
#define STYLE_047 0
#endif
#ifndef FOG
#define FOG 0
#endif
#ifndef SM5
#define SM5 0
#endif

struct ps_out
{
	float4 color : SV_Target0;
#if FOG && SM5
	float4 transmittance : SV_Target1;
#endif
};

ps_out main(float4 position : SV_Position, float2 tc : TEXCOORD0)
{
	float2 uv = tc * m_grass_bend_sway_amount.zw;
	int3 pixel = int3((uint2)position.xy, 0);
	float4 gb0 = t_albedo_translucency_rt.Load(pixel);
	float4 gb1 = t_normals_smoothness_metalness_rt.Load(pixel);
	float3 albedo = pow((abs(gb0.xyz) + 0.055) * 0.947867, 2.4);
	float translucency = gb0.w;

	// octahedral normal
	float2 e = gb1.xy * 2 - 1;
	float3 n;
	n.y = 1 - abs(e.x) - abs(e.y);
	float t = max(-n.y, 0);
	n.xz = e + (e > 0 ? -t : t);
	n = normalize(n);

#if FOG
	float3 rayleigh = m_material_parameters_0.y * float3(0.005805, 0.013563, 0.033113);
#endif
	// sun radiance at the camera: transmittance table (Bruneton mapping), faded as the disc sinks below the horizon
	float h = max(m_camera_position.y * 0.001, 0.001);
	float r = h + 6360;
	float bottom = 6360 / r;
	float rho2 = h * h + h * 12720;
	float rho = sqrt(rho2);
	float mu_horizon = -rho / r;
	float3 light = m_direction_spot_attenuation.xyz;
	float d = max(r * light.y + sqrt(max(r * r * (light.y * light.y - 1) + 41216400, 0)), 0);
	float d_min = 6420 - r;
	float d_span = rho + 875.671143 - d_min;
	float2 t_uv = float2((d - d_min) / d_span * 0.996094 + 0.001953, rho * 0.001124 + 0.007812);
	float3 sun = t_transmittance.SampleLevel(s_low_res_accumulator_sampler, t_uv, 0).xyz;
	sun *= smoothstep(-bottom * m_material_parameters_2.x, bottom * m_material_parameters_2.x, -mu_horizon - light.y);
	sun *= m_color_intensity_attenuation.xyz;
	sun *= float3(144809.859375, 129443.617188, 127098.890625);

	// position
	float depth = t_depth_rt.SampleLevel(s_accumulator_sampler, uv, 0).x;
	float3 ray = float3((1 - 2 * tc) * m_view_frustum_corner_time.xy, m_view_frustum_corner_time.z) / m_view_frustum_corner_time.z;
	float4 view_pos = float4(ray * depth, 1);
	float3 world = float3(dot(view_pos, m_V_inverted[0]), dot(view_pos, m_V_inverted[1]), dot(view_pos, m_V_inverted[2]));
	float3 to_camera = m_camera_position.xyz - world;
	float dist = sqrt(max(dot(to_camera, to_camera), 0.0001));
	float3 V = to_camera / dist;

	// BRDF: GGX, Smith-Schlick, Schlick
	float3 H = normalize(V - light);
	float ndh = saturate(dot(n, H));
	float vdh = saturate(dot(V, H));
	float ndv = min(max(dot(n, V), 0.0001), 1);
	float ndl = saturate(dot(n, -light));
	float metalness = gb1.w;
	float3 diffuse = albedo - metalness * albedo;
	float3 f0 = metalness * (albedo - 0.04) + 0.04;
	float a = 1 - gb1.z;
	a = max(a * a, 0.001);
	float a2 = a * a;
	float dd = ndh * (ndh * a2 - ndh) + 1;
	float D = a2 / (dd * dd);
	float k = a * 0.5;
	float vis = 0.25 / ((ndl * (1 - k) + k) * (ndv * (1 - k) + k));
	float f = 1 - vdh;
	float f5 = f * f;
	f5 = f5 * f5;
	f5 = f * f5;
	float3 F = (1 - f0) * f5 + f0;
	float3 specular = F * (vis * D);
	float3 lit = sun * (diffuse * (1 - F)) * ndl + ndl * (sun * specular);

	float shadow = t_shadow_mask.SampleLevel(s_accumulator_sampler, uv, 0).x;
	[branch] if (translucency > 0.01 && shadow > 0.01)
	{
		float3 through = m_material_parameters_3.z * n + light;
		float back = saturate(dot(n, through));
		float toward = saturate(dot(V, through));
		float3 s = translucency * (sun * back);
		float amount = m_material_parameters_3.x * pow(toward, m_material_parameters_3.w) + m_material_parameters_3.y;
		lit += amount * albedo * s;
	}

	ps_out o;
#if FOG
	// height fog transmittance from the camera, after fog_start_distance
	float near = min(dist / max(m_material_parameters_4.x, 0.01), 1);
	float fog_shadow = near * near * (1 - shadow) + shadow;
	float start = min(m_material_parameters_2.w / dist, 1);
	float3 to_point = -to_camera;
	float start_height = m_camera_position.y + start * to_point.y;
	float climb = to_point.y - start * to_point.y;
	float path = (1 - start) * dist;
	float density = exp2(max((m_material_parameters_0.w - start_height) * m_material_parameters_2.z, -64)) * m_material_parameters_0.z;
	float kh = max(climb * m_material_parameters_2.z, -64);
	float along = abs(climb) > 0.01 ? (1 - exp2(-kh)) / kh : 0.693147 - kh * 0.240227;
	float Tf = max(exp2(-(path * density * along)), 0.01);

	// in-scatter: the scattering table toward the horizon in the view's azimuth
	float2 flat = -V.y > -0.999 ? -V.xz : float2(0, 1);
	float3 dir;
	dir.xz = flat;
	dir.y = mu_horizon * length(flat) / (bottom - 0.002);
	dir = normalize(dir);
	float nu = dot(dir, -light);
	float disc = rho2 * (dir.y * dir.y - 1) + dir.y * dir.y * 40449600;
	bool ground = dir.y < 0 && disc >= 0;
	float u_ground = ((-r * dir.y - sqrt(max(disc, 0))) - h) / (rho - h) * 0.992188 + 0.003906;
	u_ground = rho == h ? 0.498047 : 0.5 - u_ground * 0.5;
	float u_sky = ((-r * dir.y + sqrt(max(disc + 766800, 0))) - d_min) / d_span * 0.992188 + 0.003906;
	u_sky = u_sky * 0.5 + 0.5;
	float4 sc = t_scattering.SampleLevel(s_low_res_accumulator_sampler, float2(ground ? u_ground : u_sky, t_uv.y), 0);
	float3 mie = sc.x != 0 ? sc.w * sc.xyz / sc.x * rayleigh.x / rayleigh : 0;
	float phase_r = nu * 0.031831 + 0.089127;
	float phase_m = (nu * nu + 1) * 0.019561 / pow(1.5776 - nu * 1.52, 1.5);
	float3 scatter = (sc.xyz * phase_r + phase_m * mie) * m_material_parameters_1.xyz * 683;
	float c = dot(-V, dir);
	float g = m_material_parameters_1.w;
	float phase_fog = (1 - g * g) * 0.119366 / (g * g + 2) * (c * c + 1) / pow(g * g + 1 - dot(c.xx, g.xx), 1.5);
	float amount_fog = (1 - Tf) * (phase_fog * fog_shadow);
	float3 fog = amount_fog * scatter;
#if STYLE_047
	if (m_material_parameters_1.w >= 2)
	{
		float3 view = -V;
		float kf = m_material_parameters_2.z;
		float vertical = saturate((1 - exp(to_point.y * -kf)) / (view.y * kf));
		float reach = (1 - exp(-max(dist - m_material_parameters_2.w, 0.001) / max(m_material_parameters_4.x, 1))) * (m_material_parameters_0.z * 1000);
		float at_eye = min(exp((m_camera_position.y - m_material_parameters_0.w) * -kf), 1);
		float alpha = saturate(at_eye * reach);
		if (abs(view.y) > 0.00001) alpha *= vertical;
		float3 tint = m_material_parameters_1.xyz;
		float3 sun_hue = m_color_intensity_attenuation.xyz / max(max(m_color_intensity_attenuation.x, m_color_intensity_attenuation.y), max(m_color_intensity_attenuation.z, 0.000001));
		float3 toward_sun = sun_hue * ((m_material_parameters_1.w - 2) * 2 * max(tint.x, max(tint.y, tint.z)));
		float3 colour = lerp(tint, toward_sun, max(dot(view, -light), 0));
		Tf = max(1 - alpha, 0.01);
		fog = colour * (alpha * STYLE_047_EXPOSURE_REF);
	}
#endif
#if SM5
	o.color.xyz = min((fog + lit * shadow * Tf) * m_material_parameters_2.y, 16384);
	o.color.w = 0;
	o.transmittance = float4(Tf.xxx, 0);
#else
	o.color.xyz = min((lit * shadow + fog / Tf) * m_material_parameters_2.y, 16384);
	o.color.w = Tf;
#endif
#else
	o.color.xyz = min(shadow * lit * m_material_parameters_2.y, 16384);
	o.color.w = 0;
#endif
	return o;
}
