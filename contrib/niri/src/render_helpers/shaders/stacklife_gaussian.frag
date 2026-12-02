#version 100
//_DEFINES_
#if defined(EXTERNAL)
#extension GL_OES_EGL_image_external : require
#endif

// Copyright 2026, compose-miuix-ui contributors
// SPDX-License-Identifier: Apache-2.0
// GLES port of miuix-blur/{BackdropEffectScope,internal/{BlurEffect,Shaders}}.kt
// at 66248bacc7be29ae6bdc0957de9458b42ac67732. Modified for normalized UVs,
// a CPU-supplied seven-pair kernel, and a fused saturation / horizontal pass.
precision highp float;
#if defined(EXTERNAL)
uniform samplerExternalOES tex;
#else
uniform sampler2D tex;
#endif
varying vec2 v_coords;
uniform float alpha;
uniform vec2 texel_step;
uniform float first_pass; // -1: box downsample; 1: horizontal; 0: vertical
uniform vec4 offsets0, offsets1, weights0, weights1;

vec4 sample_level(vec2 uv) {
    vec4 c = texture2D(tex, uv); // Smithay GL_LINEAR / GL_CLAMP_TO_EDGE
#if defined(NO_ALPHA)
    c.a = 1.0;
#endif
    return c;
}

vec4 saturate_sample(vec4 c) {
    if (c.a < 0.001) return c;
    vec3 rgb = c.rgb / c.a;
    float y = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    return vec4(clamp(mix(vec3(y), rgb, 1.5), 0.0, 1.0) * c.a, c.a);
}

vec4 pair(float offset, float weight) {
    if (weight == 0.0) return vec4(0.0);
    if (first_pass == 1.0) {
        // ColorControls clamps each input texel BEFORE the Gaussian's linear
        // tap. Applying it to a hardware-interpolated color gives a different
        // kernel on high-chroma boundaries. Recover the two original weights.
        vec2 d = floor(offset) * texel_step;
        vec4 a = saturate_sample(sample_level(v_coords - d))
               + saturate_sample(sample_level(v_coords + d));
        float t = fract(offset);
        if (t == 0.0) return a * weight;
        d += texel_step;
        vec4 b = saturate_sample(sample_level(v_coords - d))
               + saturate_sample(sample_level(v_coords + d));
        return mix(a, b, t) * weight;
    }
    vec2 d = offset * texel_step;
    return (sample_level(v_coords - d) + sample_level(v_coords + d)) * weight;
}

void main() {
    if (first_pass < 0.0) {
        // Miuix Downsample2x (+/-0.25 source texel), Downsample4x (+/-1).
        vec2 b = vec2(-texel_step.x, texel_step.y);
        gl_FragColor = (sample_level(v_coords - texel_step) + sample_level(v_coords + texel_step)
                      + sample_level(v_coords - b) + sample_level(v_coords + b)) * (0.25 * alpha);
        return;
    }
    vec4 c = sample_level(v_coords);
    if (first_pass == 1.0) c = saturate_sample(c);
    float sum = dot(weights0, vec4(1.0)) + dot(weights1.xyz, vec3(1.0));
    c *= max(1.0 - 2.0 * sum, 0.0);
    for (int i = 0; i < 4; i++) c += pair(offsets0[i], weights0[i]);
    for (int i = 0; i < 3; i++) c += pair(offsets1[i], weights1[i]);
    // The original two passes each make non-clear backdrop samples opaque.
    if (sum > 0.0 && c.a > 0.0039) c = vec4(c.rgb / c.a, 1.0);
    gl_FragColor = c * alpha;
}
