#version 100
//_DEFINES_
#if defined(EXTERNAL)
#extension GL_OES_EGL_image_external : require
#endif

// Copyright 2026, compose-miuix-ui contributors
// SPDX-License-Identifier: Apache-2.0
// Modified GLES port of the Apache-licensed DockLens shader (BiliPai LiquidLens
// @ 5893c2c8, adapted from Kyant0/AndroidLiquidGlass) and Miuix EdgeStrokeShader
// @ 66248bacc7be29ae6bdc0957de9458b42ac67732. One circular-corner radius,
// depthEffect=0, no dispersion; normalized, possibly transformed donor texture.
// Scene parameters: StackLife StackLifeSurface.kt, resting ACTION / CHROME.
precision highp float;
#if defined(EXTERNAL)
uniform samplerExternalOES tex;
#else
uniform sampler2D tex;
#endif
uniform float alpha;
varying vec2 v_coords;
uniform mat3 input_to_geo, geo_to_input; // storage UV <-> normalized top-down pill
uniform vec2 geo_size;                  // logical dp (not the shadow quad)
uniform float niri_scale, corner_radius, dark;
uniform sampler2D shadow_tex;           // cached Skia Alpha8 mask, no donor pixels
uniform vec4 shadow_crop;               // xywh in the padded bitmap's physical pixels
uniform vec4 bubble_tint, wash;         // straight sRGB. Negative tint alpha = unspecified.
uniform vec2 level_size;                // storage texels if downsampled; zero at 1:1

float rounded_sdf(vec2 p, vec2 half_size, float r) {
    vec2 q = abs(p) - (half_size - r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

vec2 rounded_gradient(vec2 p, vec2 half_size, float r) {
    vec2 q = abs(p) - (half_size - r);
    if (max(q.x, q.y) > 0.0) return sign(p) * normalize(max(q, 0.0));
    float x = step(q.y, q.x);
    return sign(p) * vec2(x, 1.0 - x);
}

vec4 sample_donor(vec2 uv) {
    vec4 c = texture2D(tex, uv);
#if defined(NO_ALPHA)
    c.a = 1.0;
#endif
    return c;
}

vec4 lens_texel(vec2 uv, vec2 half_size, float r, float amount, float reach) {
    vec2 p = ((input_to_geo * vec3(uv, 1.0)).xy * 2.0 - 1.0) * half_size;
    float sd = rounded_sdf(p, half_size, r);
    if (-sd >= reach) return sample_donor(uv);
    float x = 1.0 + min(sd, 0.0) / reach;
    float circle_map = 1.0 - sqrt(max(0.0, 1.0 - x * x));
    float grad_r = min(r * 1.5, min(half_size.x, half_size.y));
    vec2 g = rounded_gradient(p, half_size, grad_r);
    // Negative refractionAmount: the displaced sample is toward the inside.
    vec2 delta = -amount * circle_map * g / (2.0 * half_size);
    return sample_donor(uv + (geo_to_input * vec3(delta, 0.0)).xy);
}

vec4 lens(vec2 half_size, float r, float sd) {
    float amount = 24.0 * niri_scale * clamp(geo_size.y / 64.0, 0.0, 1.0);
    float reach = min(amount, min(half_size.x, half_size.y));
    if (level_size.x == 0.0) return lens_texel(v_coords, half_size, r, amount, reach);
    // DockLens runs at the blur recording's level. Upscale the refracted
    // texels, not the unwarped donor before refraction. The flat core needs
    // only a single ordinary bilinear sample if all four texels are inside.
    vec2 texel = 1.0 / level_size;
    vec2 dx = (input_to_geo * vec3(texel.x, 0.0, 0.0)).xy * (2.0 * half_size);
    vec2 dy = (input_to_geo * vec3(0.0, texel.y, 0.0)).xy * (2.0 * half_size);
    if (-sd >= reach + length(dx + dy)) return sample_donor(v_coords);
    vec2 grid = v_coords * level_size - 0.5;
    vec2 tl = (floor(grid) + 0.5) * texel;
    vec2 t = fract(grid);
    vec4 a = lens_texel(tl, half_size, r, amount, reach);
    vec4 b = lens_texel(tl + vec2(texel.x, 0.0), half_size, r, amount, reach);
    vec4 c = lens_texel(tl + vec2(0.0, texel.y), half_size, r, amount, reach);
    vec4 d = lens_texel(tl + texel, half_size, r, amount, reach);
    return mix(mix(a, b, t.x), mix(c, d, t.x), t.y);
}

// Nonseparable BlendMode.Hue: SetLum(SetSat(src, Sat(dst)), Lum(dst)).
// These are the PDF/Skia hue luminance weights, NOT ColorControls' Rec.709.
float lum(vec3 c) { return dot(c, vec3(0.30, 0.59, 0.11)); }
float lo3(vec3 c) { return min(c.r, min(c.g, c.b)); }
float hi3(vec3 c) { return max(c.r, max(c.g, c.b)); }
vec3 hue_blend(vec3 src, vec3 dst) {
    float chroma = hi3(src) - lo3(src);
    vec3 c = chroma > 0.0 ? (src - lo3(src)) * ((hi3(dst) - lo3(dst)) / chroma) : vec3(0.0);
    float l = lum(dst);
    c += l - lum(c);
    float low = lo3(c), high = hi3(c);
    if (low < 0.0) c = l + (c - l) * (l / (l - low));
    if (high > 1.0) c = l + (c - l) * ((1.0 - l) / (high - l));
    return c;
}

vec4 surface_color(vec4 dst) {
    if (bubble_tint.a >= 0.0) {
        vec3 src = bubble_tint.rgb;
        float a = bubble_tint.a;
        vec3 rgb = dst.a > 0.0 ? dst.rgb / dst.a : vec3(0.0);
        // Hue uses the ORIGINAL tint alpha, followed by a second draw using
        // copy(alpha=.75), not .75 times the original alpha.
        dst.rgb = dst.rgb * (1.0 - a) + a * mix(src, hue_blend(src, rgb), dst.a);
        dst.a += a * (1.0 - dst.a);
        dst = mix(dst, vec4(src, 1.0), 0.75);
    }
    return mix(dst, vec4(wash.rgb, 1.0), 0.36);
}

float edge_stroke(vec2 coord, vec2 h, float sdf, float r, float coverage) {
    float inner = niri_scale + 0.5; // 1dp bevel, biased by half a physical pixel
    float bevel = max(r, inner);
    if (all(lessThan(abs(coord - h), h - bevel))) return 0.0;
    float width = max(min(0.5 * niri_scale + 0.5, min(h.x, h.y)), 0.75);
    float band = smoothstep(-width, -width + 1.0, sdf);
    vec2 offset = coord - floor(h); // Miuix floors ONLY the normal's fold origin
    vec2 folded = abs(offset);
    float depth = smoothstep(-inner, 0.0, sdf);
    vec3 point = vec3(folded, -sqrt(max(inner * inner - depth * depth, 0.0)));
    vec2 ref = min(h - bevel, folded);
    vec2 to_point = folded - ref;
    float len = length(to_point);
    ref += (len > 0.0001 ? to_point / len : vec2(0.0, 1.0)) * (bevel - inner);
    vec2 n = vec2(0.0);
    if (all(greaterThanEqual(folded, ref))) {
        vec3 v = point - vec3(ref, 0.0);
        if (dot(v, v) > 0.0) n = normalize(v).xy * sign(offset);
    }
    // Rest -90 degrees + rememberGlassEdge(-45). EdgeLightSource defaults to
    // white, and normalizes xyz about (0.5,0.7), NOT xy alone. EdgePeak.Dual
    // intentionally lights both opposite arcs: neither dot is clamped.
    vec3 primary = normalize(vec3(-0.7071067811865475, -0.7071067811865475, -0.05));
    vec3 secondary = normalize(vec3(0.0, 0.1, -0.5));
    float p = dot(n, primary.xy), s = dot(n, secondary.xy);
    float strength = 0.75 * clamp(min(geo_size.x, geo_size.y) / 64.0, 0.0, 1.0);
    return (0.09 * band * band + p * p + 0.4 * s * s) * strength * coverage;
}

float shadow_mask(vec2 coord) {
    // Compose's mask bitmap starts 10dp before the pill origin. The fractional
    // offset is intentional: only the *bitmap dimensions* get rounded up.
    vec2 uv = (coord + 10.0 * niri_scale - shadow_crop.xy) / shadow_crop.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return 0.0;
    return texture2D(shadow_tex, uv).a;
}

void main() {
    vec2 h = geo_size * (0.5 * niri_scale);
    vec2 coord = (input_to_geo * vec3(v_coords, 1.0)).xy * (2.0 * h);
    vec2 p = coord - h;
    float r = min(corner_radius * niri_scale, min(h.x, h.y));
    float sd = rounded_sdf(p, h, r);
    float coverage = clamp(0.5 - sd, 0.0, 1.0);
    vec4 c = vec4(0.0);
    if (coverage > 0.0) {
        c = surface_color(lens(h, r, sd));
        // White premultiplied EdgeStroke, BlendMode.Plus, under the same clip
        // as the onDrawSurface fills (the rim's own coverage is separate).
        c = min(c + vec4(edge_stroke(coord, h, sd, r, coverage)), 1.0) * coverage;
    }
    if (c.a < 1.0) c.a += (1.0 - c.a) * shadow_mask(coord) * mix(0.10, 0.20, dark);
    gl_FragColor = c * alpha;
}
