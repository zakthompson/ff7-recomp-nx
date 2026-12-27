/****************************************************************************/
//    Copyright (C) 2009 Aali132                                            //
//    Copyright (C) 2018 quantumpencil                                      //
//    Copyright (C) 2018 Maxime Bacoux                                      //
//    Copyright (C) 2020 myst6re                                            //
//    Copyright (C) 2020 Chris Rizzitello                                   //
//    Copyright (C) 2020 John Pritchard                                     //
//    Copyright (C) 2026 Julian Xhokaxhiu                                   //
//    Copyright (C) 2026 ChthonVII                                          //
//                                                                          //
//    This file is part of FFNx                                             //
//                                                                          //
//    FFNx is free software: you can redistribute it and/or modify          //
//    it under the terms of the GNU General Public License as published by  //
//    the Free Software Foundation, either version 3 of the License         //
//                                                                          //
//    FFNx is distributed in the hope that it will be useful,               //
//    but WITHOUT ANY WARRANTY; without even the implied warranty of        //
//    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         //
//    GNU General Public License for more details.                          //
/****************************************************************************/

$input v_color0, v_texcoord0

#include <bgfx/bgfx_shader.sh>
#include "FFNx.colorfunctions.sh" //includes FFNx.common.sh
#include "FFNx.dither.sh"

SAMPLER2D(tex_0, 0);

uniform vec4 FSHDRFlags;

#define isHDR FSHDRFlags.x > 0.0
#define monitorNits FSHDRFlags.y

// FF7Recomp (#132): contrast-adaptive sharpening
vec3 ff7rSharpen(vec2 uv, vec3 c, float amount)
{
	vec2 px = vec2(1.0, 1.0) / vec2(textureSize(tex_0, 0));
	vec3 n = texture2D(tex_0, uv - vec2(0.0, px.y)).rgb;
	vec3 s = texture2D(tex_0, uv + vec2(0.0, px.y)).rgb;
	vec3 w = texture2D(tex_0, uv - vec2(px.x, 0.0)).rgb;
	vec3 e = texture2D(tex_0, uv + vec2(px.x, 0.0)).rgb;
	vec3 lo = min(c, min(min(n, s), min(w, e)));
	vec3 hi = max(c, max(max(n, s), max(w, e)));
	vec3 room = sqrt(clamp(min(lo, vec3_splat(1.0) - hi) / max(hi, vec3_splat(0.001)), 0.0, 1.0));
	vec3 k = room * (-amount / mix(8.0, 5.0, amount));
	return clamp((c + (n + s + w + e) * k) / (vec3_splat(1.0) + 4.0 * k), 0.0, 1.0);
}

// FF7Recomp (#114): CRT styles 2-4 (FSHDRFlags.z: 1 + crt_style)
vec3 ff7rCrtFetch(vec2 cell, vec2 res)
{
	// one cell of the 240-line grid (a bilinear tap of the frame at its centre), in linear light
	vec3 c = texture2D(tex_0, (cell + vec2_splat(0.5)) / res).rgb;
	return c * c;
}

vec3 ff7rCrtLine(vec2 cell, vec2 res, vec3 w)
{
	// one scanline: its three nearest cells, weighted by the beam's Gaussian across x
	return (ff7rCrtFetch(cell + vec2(-1.0, 0.0), res) * w.x + ff7rCrtFetch(cell, res) * w.y + ff7rCrtFetch(cell + vec2(1.0, 0.0), res) * w.z) / (w.x + w.y + w.z);
}

vec3 ff7rCrtMask(vec2 frag, float shadow, float dark, float light)
{
	// aperture grille: RGB stripes one pixel wide; shadow mask: two pixels wide, shifted per row
	float x = shadow > 0.5 ? fract((floor(frag.x) + floor(frag.y) * 3.0) / 6.0) : fract(floor(frag.x) / 3.0);
	vec3 m = vec3_splat(dark);
	if (x < 0.333) m.r = light;
	else if (x < 0.666) m.g = light;
	else m.b = light;
	return m;
}

vec2 ff7rCrtWarp(vec2 uv, vec2 warp)
{
	// the tube's curvature: the picture bulges out towards its corners
	vec2 pos = uv * 2.0 - vec2_splat(1.0);
	pos *= vec2(1.0 + pos.y * pos.y * warp.x, 1.0 + pos.x * pos.x * warp.y);
	return pos * 0.5 + vec2_splat(0.5);
}

float ff7rCrtVignette(vec2 pos)
{
	// a tube's darker edges and corners
	return pow(clamp(16.0 * pos.x * pos.y * (1.0 - pos.x) * (1.0 - pos.y), 0.0, 1.0), 0.18);
}

vec3 ff7rCrtStyled(vec2 uv, vec2 frag, float style, float curve, float vignette)
{
	// 2: TV (shadow mask), 3: flat sharp monitor (aperture grille), 4: soft TV
	// #114 follow-up: curvature and vignette are switches of their own (FSHDRFlags.w: 1, 2)
	vec2 ts = vec2(textureSize(tex_0, 0));
	vec2 res = vec2(floor(240.0 * ts.x / ts.y + 0.5), 240.0);
	vec2 warp = vec2(1.0 / 32.0, 1.0 / 24.0);
	float hardScan = -8.0;
	float hardPix = -3.0;
	vec3 mask = ff7rCrtMask(frag, 1.0, 0.5, 1.5);
	float boost = 1.5;
	if (style > 2.5 && style < 3.5) {
		warp = vec2(1.0 / 48.0, 1.0 / 36.0); hardScan = -12.0; hardPix = -4.0;
		mask = ff7rCrtMask(frag, 0.0, 0.6, 1.4); boost = 1.6;
	} else if (style > 3.5) {
		warp = vec2(1.0 / 48.0, 1.0 / 36.0); hardScan = -5.0; hardPix = -1.5;
		mask = ff7rCrtMask(frag, 1.0, 0.75, 1.25); boost = 1.15;
	}
	vec2 pos = curve > 0.5 ? ff7rCrtWarp(uv, warp) : uv;
	if (pos.x < 0.0 || pos.x > 1.0 || pos.y < 0.0 || pos.y > 1.0) return vec3_splat(0.0);
	vec2 cell = floor(pos * res);
	vec2 d = pos * res - cell - vec2_splat(0.5);   // from the cell's centre, -0.5 to 0.5
	vec3 w = vec3(exp2(hardPix * (d.x + 1.0) * (d.x + 1.0)), exp2(hardPix * d.x * d.x), exp2(hardPix * (d.x - 1.0) * (d.x - 1.0)));
	// this line and the nearer neighbour (the farther one is at least a line away: under 4%)
	float side = d.y < 0.0 ? -1.0 : 1.0;
	vec3 col = ff7rCrtLine(cell, res, w) * exp2(hardScan * d.y * d.y)
	         + ff7rCrtLine(cell + vec2(0.0, side), res, w) * exp2(hardScan * (1.0 - abs(d.y)) * (1.0 - abs(d.y)));
	col = sqrt(clamp(col * mask * boost, 0.0, 1.0));
	return vignette > 0.5 ? col * ff7rCrtVignette(pos) : col;
}

void main()
{
	vec4 color = texture2D(tex_0, v_texcoord0.xy);
	// FF7Recomp (#132): Settings > Display > Sharpen
	float ff7rSharp = floor(FSHDRFlags.w / 4.0) / 10.0;
	if (ff7rSharp > 0.0) color.rgb = ff7rSharpen(v_texcoord0.xy, color.rgb, ff7rSharp);

	if (isHDR) {
		// Dither because we will increase effective bit depth.
		// 256 is correct step size for everything except movies, which already have higher precision.
		// But unfortunately there's no way at this point to segregate movies, from other stuff, from other stuff drawn on top of movies.
		// So we just have to use 256 for everything.
		// Dither in gamma space so dither step size is proportional to quantization step size.
		// Can't dither in rec2084 gamma space because our max signal only occupies a small space near the bottom of the range.
		// It's not ideal to dither ahead of CRT color correction simulation, but doing it after is gnarly due to out-of-bounds red.
		ivec2 dimensions = textureSize(tex_0, 0);
		color.rgb = QuasirandomDither(color.rgb, v_texcoord0.xy, dimensions, dimensions, dimensions, vec3_splat(256.0), 2160.0);
		// simulate CRT color correction and gamma
		color.rgb = CRTSimulation(color.rgb); // CRT gamma-space in, linear out
		color.rgb = convertGamut_NTSCJtoREC2020(color.rgb);
		color.rgb = ApplyREC2084Curve(color.rgb, monitorNits);
	}
	else {
		color.rgb = GamutLUT(color.rgb); // AssignGamutLUT() in renderer.cpp should have bound the correct LUT
		color.rgb = toGamma(color.rgb);
    // dither with step size 256 because the LUT only has 8 bits of precision
		ivec2 dimensions = textureSize(tex_0, 0);
		color.rgb = QuasirandomDither(color.rgb, v_texcoord0.xy, dimensions, dimensions, dimensions, vec3_splat(256.0), 2160.0);
	}
	// FF7Recomp: CRT filter (crt_filter): scanlines over the game's 240 lines, an
	// aperture-grille mask on the screen's pixels, a soft vignette.
	// #114: FSHDRFlags.w: 1 curvature, 2 vignette (switches of their own, for every style)
	float crtCurve = mod(FSHDRFlags.w, 2.0);
	float crtVignette = mod(FSHDRFlags.w, 4.0) > 1.5 ? 1.0 : 0.0;
	if (FSHDRFlags.z > 1.5) {
		color.rgb = ff7rCrtStyled(v_texcoord0.xy, gl_FragCoord.xy, FSHDRFlags.z, crtCurve, crtVignette);   // #114
	} else if (FSHDRFlags.z > 0.0) {
		vec2 cpos = v_texcoord0.xy;
		if (crtCurve > 0.5) {
			cpos = ff7rCrtWarp(cpos, vec2(1.0 / 48.0, 1.0 / 36.0));
			color = (cpos.x < 0.0 || cpos.x > 1.0 || cpos.y < 0.0 || cpos.y > 1.0) ? vec4(0.0, 0.0, 0.0, 1.0) : texture2D(tex_0, cpos);
		}
		float scan = 0.5 + 0.5 * cos(6.2831853 * cpos.y * 240.0);
		color.rgb *= mix(0.68, 1.0, scan);
		float px = mod(gl_FragCoord.x, 3.0);
		vec3 mask = px < 1.0 ? vec3(1.0, 0.8, 0.8) : (px < 2.0 ? vec3(0.8, 1.0, 0.8) : vec3(0.8, 0.8, 1.0));
		vec2 d = cpos - vec2(0.5, 0.5);
		color.rgb = clamp(color.rgb * mask * 1.3 * (crtVignette > 0.5 ? 1.0 - 0.3 * dot(d, d) : 1.0), 0.0, 1.0);
	}
	gl_FragColor = color;
}
