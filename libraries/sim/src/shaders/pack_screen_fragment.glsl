R""(
#version 420 core

uniform sampler2D gameScreen;
uniform float packTime;
smooth in vec2 uv;
layout (location = 0) out vec4 color;

vec3 packPost(vec3 rgb, vec2 uv, vec2 texel);

vec3 packSample(vec2 coord) {
    return texture(gameScreen, coord).rgb;
}

void main() {
    vec2 texel = 1.0 / vec2(textureSize(gameScreen, 0));
    color = vec4(packPost(packSample(uv), uv, texel), 1.0);
}
)""
