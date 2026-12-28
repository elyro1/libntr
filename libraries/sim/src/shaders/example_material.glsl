R""(// Two bands of directional light on scenery. Keep lamps and water intact.
vec3 packMaterial(vec3 rgb, vec2 uv, vec3 albedo, vec3 light, vec3 position, vec3 normal, int effect)
{
    if (effect != 0 || length(normal) < 0.5) return rgb;
    float sun = dot(normal, normalize(vec3(-0.45, 0.8, 0.35)));
    float band = smoothstep(0.42, 0.47, sun);
    return rgb * mix(vec3(0.82, 0.87, 0.98), vec3(1.05, 1.03, 1.0), band);
}
)""
