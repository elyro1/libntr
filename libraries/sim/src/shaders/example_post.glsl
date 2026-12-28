R""(// Gentle sharpening and a warm print with cool shadows.
vec3 packPost(vec3 rgb, vec2 uv, vec2 texel)
{
    vec3 blur = 0.25 * (packSample(uv + vec2(texel.x, 0.0)) + packSample(uv - vec2(texel.x, 0.0))
                      + packSample(uv + vec2(0.0, texel.y)) + packSample(uv - vec2(0.0, texel.y)));
    vec3 sharp = rgb + clamp((rgb - blur) * 0.38, -0.055, 0.055);
    float light = dot(sharp, vec3(0.25, 0.50, 0.25));
    vec3 tint = mix(vec3(0.91, 0.98, 1.12), vec3(1.09, 1.02, 0.90), smoothstep(0.15, 0.78, light));
    return clamp((0.4 + (sharp - 0.4) * 1.06) * tint, 0.0, 1.0);
}
)""
