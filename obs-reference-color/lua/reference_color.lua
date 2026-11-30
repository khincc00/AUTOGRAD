--[[
Reference Color Match (Lua version) for OBS Studio.

A video filter that matches the colors and tone of the camera to a reference
photo in CIELAB, then applies manual fine-tuning. This is a port of the C
plugin in src/reference_color.c. It needs no DLL, so the same file works on
Windows and macOS.

Install: copy this file to any folder, then in OBS open Tools > Scripts > + and
add it. The filter appears as Source > Filters > + > Reference Color Match (Lua).

How the statistics are computed (all on the GPU, no CPU readback):
  1. Each frame is averaged into an 8x8 grid of Lab values and an 8x8 grid of
     Lab squared values. Every grid cell averages 8x8 samples spread across its
     part of the frame.
  2. Both grids are reduced to 1x1 textures (mean and mean of squares).
  3. The live statistics are smoothed over time with the Adaptation speed.
  4. The reference photo goes through the same steps once, when it is chosen.
  5. The shader moves each pixel's Lab values so the live mean and standard
     deviation match the reference (Reinhard et al., 2001).

Requires OBS Studio 33 or later (scripting API with obs_register_source).
]]

local obs = obslua

local FILTER_ID = "reference_color_lua"
local FILTER_NAME = "Reference Color Match (Lua)"
local EFFECT_NAME = "reference_color.lua effect"
local MID = 8 -- grid size for the reduction (MID x MID cells, each averaging MID x MID samples)

local SHADER = [==[
uniform float4x4 ViewProj;
uniform texture2d image;

/* Reduction and smoothing inputs. */
uniform texture2d prev_tex;
uniform texture2d cur_tex;
uniform float adapt;

/* Live and reference statistics, each a 1x1 texture. Mean and mean of squares (Lab). */
uniform texture2d src_mean_tex;
uniform texture2d src_sq_tex;
uniform texture2d ref_mean_tex;
uniform texture2d ref_sq_tex;
uniform float match_amount;

/* Fine tuning. */
uniform float brightness;
uniform float contrast;
uniform float highlights;
uniform float shadows;
uniform float black_point;
uniform float white_point;
uniform float gamma_exp;
uniform float saturation;
uniform float vibrance;
uniform float temperature;
uniform float tint;

sampler_state textureSampler {
	Filter   = Linear;
	AddressU = Clamp;
	AddressV = Clamp;
};

sampler_state pointSampler {
	Filter   = Point;
	AddressU = Clamp;
	AddressV = Clamp;
};

struct VertData {
	float4 pos : POSITION;
	float2 uv  : TEXCOORD0;
};

VertData VSDefault(VertData vert_in)
{
	VertData vert_out;
	vert_out.pos = mul(float4(vert_in.pos.xyz, 1.0), ViewProj);
	vert_out.uv  = vert_in.uv;
	return vert_out;
}

/* ---------- color space helpers ---------- */

float3 srgb_to_linear(float3 c)
{
	float3 low  = c / 12.92;
	float3 high = pow(max((c + 0.055) / 1.055, float3(0.0, 0.0, 0.0)), float3(2.4, 2.4, 2.4));
	return lerp(low, high, step(float3(0.04045, 0.04045, 0.04045), c));
}

float3 linear_to_srgb(float3 c)
{
	float3 cl = saturate(c);
	float3 low  = cl * 12.92;
	float3 high = 1.055 * pow(cl, float3(1.0 / 2.4, 1.0 / 2.4, 1.0 / 2.4)) - 0.055;
	return lerp(low, high, step(float3(0.0031308, 0.0031308, 0.0031308), cl));
}

/* sRGB (0..1) -> CIELAB, D65. */
float3 rgb_to_lab(float3 c)
{
	float3 lin = srgb_to_linear(c);

	float X = dot(lin, float3(0.4124564, 0.3575761, 0.1804375)) / 0.95047;
	float Y = dot(lin, float3(0.2126729, 0.7151522, 0.0721750));
	float Z = dot(lin, float3(0.0193339, 0.1191920, 0.9503041)) / 1.08883;

	float3 xyz = float3(X, Y, Z);
	float3 cube_root = pow(max(xyz, float3(1e-6, 1e-6, 1e-6)), float3(1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0));
	float3 f = lerp(7.787 * xyz + 0.137931, cube_root,
			step(float3(0.008856, 0.008856, 0.008856), xyz));

	return float3(116.0 * f.y - 16.0, 500.0 * (f.x - f.y), 200.0 * (f.y - f.z));
}

/* CIELAB -> sRGB (0..1). */
float3 lab_to_rgb(float3 lab)
{
	float fy = (lab.x + 16.0) / 116.0;
	float fx = fy + lab.y / 500.0;
	float fz = fy - lab.z / 200.0;

	float3 f = float3(fx, fy, fz);
	float3 g = lerp((f - 0.137931) / 7.787, f * f * f,
			step(float3(0.206897, 0.206897, 0.206897), f));

	float X = g.x * 0.95047;
	float Y = g.y;
	float Z = g.z * 1.08883;

	float3 lin;
	lin.r =  3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z;
	lin.g = -0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z;
	lin.b =  0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z;

	return linear_to_srgb(lin);
}

/* ---------- statistics ---------- */

/* Standard deviation from the mean and the mean of squares, with a floor of 0.001. */
float3 std_from_moments(float3 mean, float3 sq)
{
	float3 var = max(sq - mean * mean, float3(0.0, 0.0, 0.0));
	return max(sqrt(var), float3(0.001, 0.001, 0.001));
}

/* ---------- reference match ---------- */

float3 reference_match(float3 rgb)
{
	float3 lab = rgb_to_lab(rgb);

	float3 src_m = src_mean_tex.Sample(pointSampler, float2(0.5, 0.5)).rgb;
	float3 src_s = std_from_moments(src_m, src_sq_tex.Sample(pointSampler, float2(0.5, 0.5)).rgb);
	float3 ref_m = ref_mean_tex.Sample(pointSampler, float2(0.5, 0.5)).rgb;
	float3 ref_s = std_from_moments(ref_m, ref_sq_tex.Sample(pointSampler, float2(0.5, 0.5)).rgb);

	/* Mean/std transfer on all three channels. L can move by a moderate factor;
	 * chroma can grow from a neutral source. */
	float3 ratio = ref_s / src_s;
	ratio = clamp(ratio, float3(0.4, 0.0, 0.0), float3(2.5, 3.0, 3.0));

	float3 mapped = (lab - src_m) * ratio + ref_m;
	lab = lerp(lab, mapped, match_amount);

	return lab_to_rgb(lab);
}

/* ---------- fine tuning ---------- */

float3 apply_tone(float3 rgb)
{
	/* Levels. */
	rgb = (rgb - black_point) / max(white_point - black_point, 0.001);

	/* Brightness and contrast. */
	rgb += brightness * 0.25;
	rgb = (rgb - 0.5) * contrast + 0.5;

	/* Highlights and shadows, weighted by luminance. */
	float l = dot(saturate(rgb), float3(0.2126, 0.7152, 0.0722));
	float hi_w = smoothstep(0.5, 1.0, l);
	float sh_w = 1.0 - smoothstep(0.0, 0.5, l);
	rgb += highlights * 0.3 * hi_w + shadows * 0.3 * sh_w;

	/* Gamma. */
	rgb = pow(saturate(rgb), float3(gamma_exp, gamma_exp, gamma_exp));

	/* Temperature (blue to orange) and tint (green to magenta). */
	rgb.r *= 1.0 + temperature * 0.15 + tint * 0.05;
	rgb.g *= 1.0 - tint * 0.15;
	rgb.b *= 1.0 - temperature * 0.15 + tint * 0.05;

	/* Saturation, with vibrance boosting low-saturation pixels more. */
	float3 s = saturate(rgb);
	float luma = dot(s, float3(0.2126, 0.7152, 0.0722));
	float chroma = max(max(s.r, s.g), s.b) - min(min(s.r, s.g), s.b);
	float factor = saturation * (1.0 + vibrance * (1.0 - chroma));
	rgb = luma + (rgb - luma) * factor;

	return saturate(rgb);
}

/* ---------- pixel shaders ---------- */

float4 PSReferenceColor(VertData vert_in) : TARGET
{
	float4 px = image.Sample(textureSampler, vert_in.uv);

	/* Work on straight (non-premultiplied) color. */
	float alpha = px.a;
	float3 rgb = (alpha > 0.0) ? px.rgb / alpha : px.rgb;
	rgb = saturate(rgb);

	if (match_amount > 0.0)
		rgb = reference_match(rgb);

	rgb = apply_tone(rgb);

	return float4(rgb * alpha, alpha);
}

/* Average of the MID x MID input samples that belong to this output cell, in Lab. */
float4 PSLabMean(VertData vert_in) : TARGET
{
	float3 sum = float3(0.0, 0.0, 0.0);
	const float cell = 1.0 / 8.0;
	for (int j = 0; j < 8; j++) {
		for (int i = 0; i < 8; i++) {
			float2 off = ((float2(float(i), float(j)) + 0.5) / 8.0 - 0.5) * cell;
			float3 c = saturate(image.Sample(textureSampler, vert_in.uv + off).rgb);
			sum += rgb_to_lab(c);
		}
	}
	return float4(sum / 64.0, 1.0);
}

/* Same as PSLabMean, but the mean of squared Lab values. */
float4 PSLabSq(VertData vert_in) : TARGET
{
	float3 sum = float3(0.0, 0.0, 0.0);
	const float cell = 1.0 / 8.0;
	for (int j = 0; j < 8; j++) {
		for (int i = 0; i < 8; i++) {
			float2 off = ((float2(float(i), float(j)) + 0.5) / 8.0 - 0.5) * cell;
			float3 c = saturate(image.Sample(textureSampler, vert_in.uv + off).rgb);
			float3 lab = rgb_to_lab(c);
			sum += lab * lab;
		}
	}
	return float4(sum / 64.0, 1.0);
}

/* Average of an 8x8 texture into one texel. */
float4 PSReduce(VertData vert_in) : TARGET
{
	float3 sum = float3(0.0, 0.0, 0.0);
	for (int j = 0; j < 8; j++) {
		for (int i = 0; i < 8; i++) {
			float2 uv = float2((float(i) + 0.5) / 8.0, (float(j) + 0.5) / 8.0);
			sum += image.Sample(pointSampler, uv).rgb;
		}
	}
	return float4(sum / 64.0, 1.0);
}

/* Exponential smoothing: prev + adapt * (cur - prev). */
float4 PSSmooth(VertData vert_in) : TARGET
{
	float4 prev = prev_tex.Sample(pointSampler, float2(0.5, 0.5));
	float4 cur = cur_tex.Sample(pointSampler, float2(0.5, 0.5));
	return lerp(prev, cur, adapt);
}

technique Draw
{
	pass
	{
		vertex_shader = VSDefault(vert_in);
		pixel_shader  = PSReferenceColor(vert_in);
	}
}

technique LabMean
{
	pass
	{
		vertex_shader = VSDefault(vert_in);
		pixel_shader  = PSLabMean(vert_in);
	}
}

technique LabSq
{
	pass
	{
		vertex_shader = VSDefault(vert_in);
		pixel_shader  = PSLabSq(vert_in);
	}
}

technique Reduce
{
	pass
	{
		vertex_shader = VSDefault(vert_in);
		pixel_shader  = PSReduce(vert_in);
	}
}

technique Smooth
{
	pass
	{
		vertex_shader = VSDefault(vert_in);
		pixel_shader  = PSSmooth(vert_in);
	}
}
]==]

local PARAM_NAMES = {
	"image", "prev_tex", "cur_tex", "adapt",
	"src_mean_tex", "src_sq_tex", "ref_mean_tex", "ref_sq_tex",
	"match_amount", "brightness", "contrast", "highlights", "shadows",
	"black_point", "white_point", "gamma_exp", "saturation", "vibrance",
	"temperature", "tint",
}

-- ---------------------------------------------------------------------------
-- Helpers
-- ---------------------------------------------------------------------------

local function make_zero_vec4()
	local v = obs.vec4()
	obs.vec4_zero(v)
	return v
end

local function cache_params(effect)
	local p = {}
	for _, name in ipairs(PARAM_NAMES) do
		p[name] = obs.gs_effect_get_param_by_name(effect, name)
	end
	return p
end

local function set_float(param, value)
	if param then obs.gs_effect_set_float(param, value) end
end

local function set_tex(param, tex)
	if param and tex then obs.gs_effect_set_texture(param, tex) end
end

local function new_target(f)
	return obs.gs_texrender_create(obs.GS_RGBA32F, obs.GS_ZS_NONE)
end

-- A texrender can only begin again after it was reset (gs_texrender_begin fails otherwise).
local function begin_target(tr, w, h)
	obs.gs_texrender_reset(tr)
	return obs.gs_texrender_begin(tr, w, h)
end

local function tex_of(tr)
	return obs.gs_texrender_get_texture(tr)
end

-- Clears a target to zero, so smoothing starts from a known value.
local function clear_target(f, tr, w, h)
	if not begin_target(tr, w, h) then return end
	obs.gs_clear(obs.GS_CLEAR_COLOR, f.zero, 0.0, 0)
	obs.gs_texrender_end(tr)
end

-- Runs one technique of the effect over a w x h target. `input` is bound to "image".
local function render_pass(f, tr, w, h, tech, input)
	if not begin_target(tr, w, h) then return end
	obs.gs_clear(obs.GS_CLEAR_COLOR, f.zero, 0.0, 0)
	obs.gs_ortho(0.0, w, 0.0, h, -100.0, 100.0)
	set_tex(f.p.image, input)
	while obs.gs_effect_loop(f.effect, tech) do
		obs.gs_draw_sprite(nil, 0, w, h)
	end
	obs.gs_texrender_end(tr)
end

-- Runs one technique over the filter's input (the video frame) into a MID x MID target.
local function source_pass(f, tr, tech)
	if not begin_target(tr, MID, MID) then return end
	obs.gs_clear(obs.GS_CLEAR_COLOR, f.zero, 0.0, 0)
	obs.gs_ortho(0.0, MID, 0.0, MID, -100.0, 100.0)
	obs.obs_source_process_filter_tech_end(f.source, f.effect, MID, MID, tech)
	obs.gs_texrender_end(tr)
end

-- Reduces a MID x MID target to 1x1 (the average of all its cells).
local function reduce_pass(f, src_tr, dst_tr)
	render_pass(f, dst_tr, 1, 1, "Reduce", tex_of(src_tr))
end

-- ---------------------------------------------------------------------------
-- Live statistics (runs on the video thread, inside process_filter_begin)
-- ---------------------------------------------------------------------------

local function sample_live(f)
	source_pass(f, f.mid_mean, "LabMean")
	source_pass(f, f.mid_sq, "LabSq")
	reduce_pass(f, f.mid_mean, f.cur_mean)
	reduce_pass(f, f.mid_sq, f.cur_sq)

	-- The first measurement is taken as is; later ones are smoothed.
	local a = f.has_src and f.adapt or 1.0
	local nxt = 3 - f.cur

	set_tex(f.p.prev_tex, tex_of(f.acc_mean[f.cur]))
	set_tex(f.p.cur_tex, tex_of(f.cur_mean))
	set_float(f.p.adapt, a)
	render_pass(f, f.acc_mean[nxt], 1, 1, "Smooth", nil)

	set_tex(f.p.prev_tex, tex_of(f.acc_sq[f.cur]))
	set_tex(f.p.cur_tex, tex_of(f.cur_sq))
	render_pass(f, f.acc_sq[nxt], 1, 1, "Smooth", nil)

	f.cur = nxt
	f.has_src = true
end

-- ---------------------------------------------------------------------------
-- Reference photo (runs when the file changes)
-- ---------------------------------------------------------------------------

local function load_reference(f, path)
	f.has_ref = false
	if not path or path == "" then return end

	obs.obs_enter_graphics()
	local tex = obs.gs_texture_create_from_file(path)
	if tex then
		render_pass(f, f.ref_mid_mean, MID, MID, "LabMean", tex)
		render_pass(f, f.ref_mid_sq, MID, MID, "LabSq", tex)
		render_pass(f, f.ref_mean, 1, 1, "Reduce", tex_of(f.ref_mid_mean))
		render_pass(f, f.ref_sq, 1, 1, "Reduce", tex_of(f.ref_mid_sq))
		obs.gs_texture_destroy(tex)
		f.has_ref = true
	else
		obs.blog(obs.LOG_WARNING, "[" .. FILTER_ID .. "] could not read reference image: " .. path)
	end
	obs.obs_leave_graphics()
end

-- ---------------------------------------------------------------------------
-- Settings (same names and ranges as the C plugin)
-- ---------------------------------------------------------------------------

local function load_settings(f, s)
	f.match_enabled = obs.obs_data_get_bool(s, "match_enabled")
	f.match_strength = obs.obs_data_get_int(s, "match_strength") / 100.0
	f.adapt = obs.obs_data_get_int(s, "adapt_speed") / 100.0
	if f.adapt < 0.001 then f.adapt = 0.001 end
	if f.adapt > 1.0 then f.adapt = 1.0 end

	f.brightness = obs.obs_data_get_int(s, "brightness") / 100.0
	f.contrast = 1.0 + obs.obs_data_get_int(s, "contrast") / 100.0
	f.highlights = obs.obs_data_get_int(s, "highlights") / 100.0
	f.shadows = obs.obs_data_get_int(s, "shadows") / 100.0
	f.black_point = obs.obs_data_get_int(s, "black_level") / 100.0 * 0.3
	f.white_point = 1.0 - obs.obs_data_get_int(s, "white_level") / 100.0 * 0.3

	local gamma = obs.obs_data_get_double(s, "gamma")
	if gamma < 0.1 then gamma = 0.1 end
	f.gamma_exp = 1.0 / gamma

	f.saturation = obs.obs_data_get_int(s, "saturation") / 100.0
	f.vibrance = obs.obs_data_get_int(s, "vibrance") / 100.0
	f.temperature = obs.obs_data_get_int(s, "temperature") / 100.0
	f.tint = obs.obs_data_get_int(s, "tint") / 100.0
end

local function apply_settings(f, s)
	load_settings(f, s)

	local path = obs.obs_data_get_string(s, "reference_path")
	if f.ref_path ~= path then
		f.ref_path = path
		load_reference(f, path)
	end
end

-- ---------------------------------------------------------------------------
-- Filter callbacks
-- ---------------------------------------------------------------------------

local function rc_get_name()
	return FILTER_NAME
end

local function rc_create(settings, source)
	local f = {
		source = source,
		zero = make_zero_vec4(),
		cur = 1,
		has_src = false,
		has_ref = false,
		ref_path = nil,
		match_enabled = false,
		match_strength = 0.0,
		adapt = 0.05,
	}

	obs.obs_enter_graphics()
	f.effect = obs.gs_effect_create(SHADER, EFFECT_NAME, nil)
	if f.effect then
		f.p = cache_params(f.effect)

		f.mid_mean = new_target(f)
		f.mid_sq = new_target(f)
		f.cur_mean = new_target(f)
		f.cur_sq = new_target(f)
		f.acc_mean = { new_target(f), new_target(f) }
		f.acc_sq = { new_target(f), new_target(f) }
		f.ref_mid_mean = new_target(f)
		f.ref_mid_sq = new_target(f)
		f.ref_mean = new_target(f)
		f.ref_sq = new_target(f)

		-- Start the smoothed accumulators at zero; the first measurement replaces them.
		clear_target(f, f.acc_mean[1], 1, 1)
		clear_target(f, f.acc_mean[2], 1, 1)
		clear_target(f, f.acc_sq[1], 1, 1)
		clear_target(f, f.acc_sq[2], 1, 1)
		clear_target(f, f.ref_mean, 1, 1)
		clear_target(f, f.ref_sq, 1, 1)
	else
		obs.blog(obs.LOG_ERROR, "[" .. FILTER_ID .. "] failed to create the shader")
	end
	obs.obs_leave_graphics()

	if f.effect then
		apply_settings(f, settings)
	end
	return f
end

local function rc_destroy(f)
	if not f then return end
	obs.obs_enter_graphics()
	local targets = {
		f.mid_mean, f.mid_sq, f.cur_mean, f.cur_sq,
		f.acc_mean and f.acc_mean[1], f.acc_mean and f.acc_mean[2],
		f.acc_sq and f.acc_sq[1], f.acc_sq and f.acc_sq[2],
		f.ref_mid_mean, f.ref_mid_sq, f.ref_mean, f.ref_sq,
	}
	for _, tr in ipairs(targets) do
		if tr then obs.gs_texrender_destroy(tr) end
	end
	if f.effect then obs.gs_effect_destroy(f.effect) end
	obs.obs_leave_graphics()
end

local function rc_get_defaults(settings)
	obs.obs_data_set_default_bool(settings, "match_enabled", true)
	obs.obs_data_set_default_int(settings, "match_strength", 100)
	obs.obs_data_set_default_int(settings, "adapt_speed", 5)

	obs.obs_data_set_default_int(settings, "brightness", 0)
	obs.obs_data_set_default_int(settings, "contrast", 0)
	obs.obs_data_set_default_int(settings, "highlights", 0)
	obs.obs_data_set_default_int(settings, "shadows", 0)
	obs.obs_data_set_default_int(settings, "black_level", 0)
	obs.obs_data_set_default_int(settings, "white_level", 0)
	obs.obs_data_set_default_double(settings, "gamma", 1.0)
	obs.obs_data_set_default_int(settings, "saturation", 100)
	obs.obs_data_set_default_int(settings, "vibrance", 0)
	obs.obs_data_set_default_int(settings, "temperature", 0)
	obs.obs_data_set_default_int(settings, "tint", 0)
end

local function rc_get_properties(f)
	local props = obs.obs_properties_create()
	obs.obs_properties_add_path(props, "reference_path", "Reference image", obs.OBS_PATH_FILE,
		"Images (*.jpg *.jpeg *.png *.bmp *.tga *.gif *.psd);;All files (*.*)", nil)
	obs.obs_properties_add_bool(props, "match_enabled", "Auto-match to reference")
	obs.obs_properties_add_int_slider(props, "match_strength", "Match strength (%)", 0, 100, 1)
	obs.obs_properties_add_int_slider(props, "adapt_speed", "Adaptation speed (%/frame)", 1, 50, 1)

	local tone = obs.obs_properties_create()
	obs.obs_properties_add_group(props, "fine_tuning", "Fine tuning", obs.OBS_GROUP_NORMAL, tone)
	obs.obs_properties_add_int_slider(tone, "brightness", "Brightness", -100, 100, 1)
	obs.obs_properties_add_int_slider(tone, "contrast", "Contrast", -100, 100, 1)
	obs.obs_properties_add_int_slider(tone, "highlights", "Highlights", -100, 100, 1)
	obs.obs_properties_add_int_slider(tone, "shadows", "Shadows", -100, 100, 1)
	obs.obs_properties_add_int_slider(tone, "black_level", "Black level", 0, 100, 1)
	obs.obs_properties_add_int_slider(tone, "white_level", "White level", 0, 100, 1)
	obs.obs_properties_add_float_slider(tone, "gamma", "Gamma", 0.5, 2.0, 0.01)
	obs.obs_properties_add_int_slider(tone, "saturation", "Saturation (%)", 0, 200, 1)
	obs.obs_properties_add_int_slider(tone, "vibrance", "Vibrance", -100, 100, 1)
	obs.obs_properties_add_int_slider(tone, "temperature", "Temperature (cool / warm)", -100, 100, 1)
	obs.obs_properties_add_int_slider(tone, "tint", "Tint (green / magenta)", -100, 100, 1)

	return props
end

local function rc_update(f, settings)
	if f then apply_settings(f, settings) end
end

local function rc_video_render(f, effect)
	if not f or not f.effect or not f.p then
		obs.obs_source_skip_video_filter(f.source)
		return
	end

	if not obs.obs_source_process_filter_begin(f.source, obs.GS_RGBA, obs.OBS_NO_DIRECT_RENDERING) then
		return
	end

	local want_match = f.match_enabled and f.match_strength > 0.0 and f.has_ref
	if want_match then
		sample_live(f)
	end
	local apply_match = want_match and f.has_src

	set_float(f.p.match_amount, apply_match and f.match_strength or 0.0)
	set_tex(f.p.src_mean_tex, tex_of(f.acc_mean[f.cur]))
	set_tex(f.p.src_sq_tex, tex_of(f.acc_sq[f.cur]))
	set_tex(f.p.ref_mean_tex, tex_of(f.ref_mean))
	set_tex(f.p.ref_sq_tex, tex_of(f.ref_sq))

	set_float(f.p.brightness, f.brightness)
	set_float(f.p.contrast, f.contrast)
	set_float(f.p.highlights, f.highlights)
	set_float(f.p.shadows, f.shadows)
	set_float(f.p.black_point, f.black_point)
	set_float(f.p.white_point, f.white_point)
	set_float(f.p.gamma_exp, f.gamma_exp)
	set_float(f.p.saturation, f.saturation)
	set_float(f.p.vibrance, f.vibrance)
	set_float(f.p.temperature, f.temperature)
	set_float(f.p.tint, f.tint)

	obs.obs_source_process_filter_end(f.source, f.effect, 0, 0)
end

-- ---------------------------------------------------------------------------
-- Registration
-- ---------------------------------------------------------------------------

local info = {}
info.id = FILTER_ID
info.type = obs.OBS_SOURCE_TYPE_FILTER
info.output_flags = obs.OBS_SOURCE_VIDEO
info.get_name = rc_get_name
info.create = rc_create
info.destroy = rc_destroy
info.get_defaults = rc_get_defaults
info.get_properties = rc_get_properties
info.update = rc_update
info.video_render = rc_video_render

function script_description()
	return "Reference Color Match (Lua): matches a filter's colors and tone to a reference photo, with manual fine-tuning. Add it from Source > Filters > + > " .. FILTER_NAME .. "."
end

function script_load(settings)
	obs.obs_register_source(info)
end
