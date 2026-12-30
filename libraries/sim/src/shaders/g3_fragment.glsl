R""(
#version 420 core

uniform sampler2D myTexture;
uniform int useTexture;
uniform int polygonMode;
uniform int useWBuffer;
uniform vec4 depthViewport;
uniform float clipScaleX;
flat in vec3 depthPlane;
// 0: all pixels, 1: opaque pixels, 2: translucent pixels.
uniform int alphaPass;
uniform int useFog;
uniform vec4 fogColor;
uniform float fogDepthBoundary[32];
uniform float fogDensity[32];
// Field color grade: exposure, saturation and contrast, then a split tone
// tinting shadows and highlights separately. Identity outside the field.
uniform vec3 gradeShadows;
uniform vec3 gradeHighlights;
uniform vec3 gradeParams; // exposure, saturation, contrast
uniform vec4 atmosphereFog;
uniform vec2 atmosphereRange;
uniform int fieldEffectMode;
uniform int fieldEmissionOnly;
uniform float fieldEffectPhase;
// Per-material weight of the light this pixel adds to the bloom pass.
uniform float fieldEmissionWeight;
uniform int fieldSurface;
uniform bool packWorld;
// World center and strength; radii xz and slope xz. See mode 23.
uniform vec4 fieldContactShadow[2];
uniform int fieldWorld;
uniform float fieldTime;
uniform float fieldWetness;
// How the rain looks; see SIMRain. rain: how full the puddles are, storm,
// lightning, and 1 while any of this is set.
uniform vec4 rain;
uniform vec2 rainDrift;
uniform vec3 rainSky;
uniform vec4 rainSteps[6];
// How deep puddles get, in cells of 2 world units, wrapping every 3x2 chunks.
uniform sampler2D puddleDepth;
// The last frame's scene without the falling rain, for puddles to mirror: its
// camera, the view's place in the texture, and how depth maps to clip w.
uniform int sceneReady;
uniform sampler2D sceneColor;
uniform sampler2D sceneDepth;
uniform sampler2D sceneSprites; // Red: a sprite, not world geometry.
uniform mat3 sceneFromWorld;
uniform vec3 sceneOffset;
uniform vec4 sceneView;
uniform vec4 sceneRange;
uniform vec4 groundMist;
uniform vec2 groundMistLayer; // Base height and depth.
// Light falling through a forest canopy: its color and strength, the tint of
// the shade between, and how far it slants along x and z per unit of height.
uniform vec4 canopyLight;
uniform vec3 canopyShade;
uniform vec2 canopySlant;
uniform mat3 worldFromClip;
// Lights mirrored in water: where on the water (x, z), the light's height
// above it and its strength, and color.
uniform vec4 emitterPosition[48];
uniform vec3 emitterColor[48];
uniform int emitterCount;
// Down the screen along the ground, the way reflections stretch.
uniform vec2 reflectionDown;
uniform vec3 worldFromClipOffset;
uniform vec3 cameraWorld;
// The battle arena (field effects 30 to 33; see SIM_SetArena). Detail
// textures: 0 the ground's, 1 the platforms'.
uniform sampler2D arenaTexture0;
uniform sampler2D arenaTexture1;
uniform sampler2D arenaTexture2;
uniform vec3 arenaScenery;
uniform vec3 arenaMean[2];
// 0: time, wind x, z, strength. 1: ground kind, detail size, strength, the
// ground's radius. 2: sky kind, cloud cover, cloud base height, reserved.
// 3, 4: a platform's center x, z, radius, shown. 5: platform detail on, size,
// strength, where its patch ends with grass around it (0: its whole model).
// 6: the grass's tip color and how much of it the blades take. 7: the ground
// as a mirror: how much of an image it shows, up to which height, how much
// ripples break the image up, 1 if the platforms mirror too.
uniform vec4 arena[8];
// The view's depth (-1 to 1) at a clip w: x + y / w. For mode 35's Z buffer.
uniform vec2 arenaDepth;
// What stands in the arena casts soft shadows on it. Two vectors a shadow, an
// ellipse on the ground: its center x, z and the direction of its long axis;
// one over its half length and half width, its strength.
uniform vec4 arenaShadow[16];
uniform int arenaShadowCount;
smooth in vec2 fragTexCoord;
smooth in vec4 weightedColor;
smooth in float colorWeight;
layout (location = 0) out vec4 color;
layout (location = 1) out vec4 fogData;
// Light emitted by this pixel, blended like color so nearer surfaces occlude it.
layout (location = 2) out vec4 emission;

#ifdef SIM_PACK_MATERIAL
uniform float packTime;
vec3 packMaterial(vec3 rgb, vec2 uv, vec3 albedo, vec3 light, vec3 position, vec3 normal, int effect);
#endif

vec3 Grade(vec3 c)
{
    c *= gradeParams.x;
    float luma = dot(c, vec3(0.25,0.5,0.25));
    c = mix(vec3(luma), c, gradeParams.y);
    // Contrast pivots around a mid-dark value so night scenes keep detail.
    c = max(vec3(0.0), 0.35 + (c - 0.35) * gradeParams.z);
    float tone = smoothstep(0.05, 0.65, dot(c, vec3(0.25,0.5,0.25)));
    return c * mix(gradeShadows, gradeHighlights, tone);
}

uint HashCell(ivec2 cell)
{
    uint h = uint(cell.x) * 1597334677u ^ uint(cell.y) * 3812015801u;
    h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
    return h;
}
// Smooth value noise in 0..1 on a grid of the given cell size.
float ValueNoise(vec2 p, float size)
{
    vec2 g = p / size, f = fract(g);
    ivec2 c = ivec2(floor(g));
    f = f * f * (3.0 - 2.0 * f);
    float a = float(HashCell(c) & 1023u), b = float(HashCell(c + ivec2(1, 0)) & 1023u);
    float d = float(HashCell(c + ivec2(0, 1)) & 1023u), e = float(HashCell(c + ivec2(1, 1)) & 1023u);
    return mix(mix(a, b, f.x), mix(d, e, f.x), f.y) / 1023.0;
}
// The rays within a shaft of light, across running from -1 to 1. They stay in
// place and come and go as leaves move above.
float CanopyRays(float across, float x)
{
    return ValueNoise(vec2(across * 4.5 + x * 0.004, fieldTime * 0.22), 1.0);
}
// Light through the canopy at a point of the forest floor, from 0 in shade to
// 1. It only changes in brightness: moving edges crawl over the pixel art.
// The gaps' cells and hashes are repeated on the CPU, which stands a shaft of
// light over each pool (SIM_CanopyPool); keep both alike. level is 1 on flat
// ground, where leaves shape the light. On trees and cliffs that would look
// like stains, so towards 0 the pools get plain soft edges.
float CanopyLight(vec2 p, float level)
{
    ivec2 base = ivec2(floor(p / 88.0 - 0.5));
    float shade = 1.0;
    for (int i = 0; i < 4; i++) {
        ivec2 cell = base + ivec2(i & 1, i >> 1);
        uint h = HashCell(cell + ivec2(91, 37));
        if ((h & 7u) >= 5u) continue;
        vec2 center = (vec2(cell) + 0.5) * 88.0 + (vec2(float((h >> 3) & 31u), float((h >> 8) & 31u)) / 31.0 - 0.5) * 36.0;
        float radius = 24.0 + float((h >> 13) & 15u) * 1.4;
        // Too small a gap for a shaft; light without one looks out of place.
        if (radius < 31.0) continue;
        vec2 d = (p - center) / radius;
        float reach = length(d * vec2(1.0, 1.2));
        if (reach > 1.45) continue;
        // Leaves shape the outline, and let small dapples through around it.
        float pool = 1.0 - smoothstep(0.62, 0.90, reach + (ValueNoise(p + 211.0, 13.0) - 0.5) * 0.7);
        pool = mix(1.0 - smoothstep(0.1, 1.1, reach), pool, level);
        float dapples = level * smoothstep(0.62, 0.78, ValueNoise(p + 57.0, 9.0)) * (1.0 - smoothstep(1.05, 1.45, reach));
        // The rays of the shaft above reach the ground.
        pool = max(pool, dapples * 0.7) * (0.72 + 0.4 * CanopyRays(d.x / 0.72, p.x));
        shade *= 1.0 - clamp(pool, 0.0, 1.0);
    }
    return 1.0 - shade;
}
// Drops hitting a surface, on the DS pixel grid (world units): a bright dot
// that bursts into two flying specks. Each 8x8 pixel cell takes one at a time.
// density is the share of cells that do.
float RainImpacts(vec2 pixelPosition, float density)
{
    ivec2 pixel = ivec2(floor(pixelPosition));
    ivec2 cell = ivec2(floor(vec2(pixel) / 8.0));
    float clock = fieldTime * 4.2 + float(HashCell(cell + ivec2(17, 53)) & 1023u) / 1023.0 * 8.0;
    int turn = int(clock);
    uint h = HashCell(cell * 3 + ivec2(turn * 71, turn * 29));
    if (float(h & 255u) >= density * 256.0) return 0.0;
    ivec2 d = pixel - cell * 8 - 2 - ivec2(int((h >> 8) & 3u), int((h >> 10) & 3u));
    float life = clock - float(turn);
    if (life < 0.2) return d == ivec2(0) || d == ivec2(0, -1) ? 1.0 : 0.0;
    int side = abs(d.x);
    if (life < 0.42) return side == 1 && d.y == -1 ? 0.85 : 0.0;
    if (life < 0.62) return side == 2 && d.y == -1 ? 0.45 : 0.0;
    return 0.0;
}
// The rings those drops leave on a puddle: how far they shift what it mirrors
// (in pixels) and how much their slopes catch the light.
vec3 RainRipples(vec2 pixelPosition, float amount)
{
    ivec2 pixel = ivec2(floor(pixelPosition));
    ivec2 cell = ivec2(floor(vec2(pixel) / 9.0));
    vec2 slope = vec2(0.0);
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            ivec2 c = cell + ivec2(dx, dy);
            float clock = fieldTime * 1.5 + float(HashCell(c + ivec2(31, 77)) & 1023u) / 1023.0 * 8.0;
            int turn = int(clock);
            uint h = HashCell(c * 3 + ivec2(turn * 37, turn * 83));
            if (float(h & 255u) >= amount * 256.0) continue;
            vec2 center = vec2(c * 9) + vec2(float((h >> 8) & 7u), float((h >> 11) & 7u)) + 1.0;
            float life = clock - float(turn);
            vec2 d = vec2(pixel) + 0.5 - center;
            d.y *= 1.2;
            float reach = length(d), radius = 0.6 + life * 6.0;
            float wave = 1.0 - smoothstep(0.4, 1.3, abs(reach - radius));
            slope += d / max(reach, 0.5) * wave * (1.0 - life) * (1.0 - life);
        }
    for (int i = 0; i < 6; i++) {
        vec4 ring = rainSteps[i];
        if (ring.z >= 1.0) continue;
        vec2 d = pixelPosition - ring.xy;
        d.y *= 1.2;
        float reach = length(d), radius = 2.0 + ring.z * 17.0;
        float wave = 1.0 - smoothstep(0.5, 1.8, abs(reach - radius));
        wave += 0.6 * (1.0 - smoothstep(0.5, 1.6, abs(reach - radius * 0.55)));
        slope += d / max(reach, 0.5) * wave * (1.0 - ring.z) * ring.w;
    }
    return vec3(slope * 1.6, dot(slope, vec2(-0.35, -0.94)));
}
// How the rings around a fallen drop catch the light, from -1 to 1: d is the
// distance from it in pixels, age the seconds since it fell. A few waves run
// outwards and die away. On open water the drop bounces and falls back in,
// which sends out a second, weaker set.
float DripRings(vec2 d, float age, float reach, bool bounce)
{
    float r = length(d), light = 0.0;
    for (int i = 0; i < (bounce ? 2 : 1); i++) {
        float t = age - 0.46 * float(i);
        if (t <= 0.0) break;
        float front = 1.0 + reach * (1.0 - exp(-1.5 * t));
        float behind = front - r;
        // Three waves follow the front, each lower than the one before it.
        float wave = sin(behind * 1.45) * smoothstep(-1.2, 0.6, behind) * exp(-max(behind, 0.0) * 0.20);
        light += wave * exp(-1.9 * t) * (i == 0 ? 1.0 : 0.6);
    }
    // Slopes toward the light in the north shine and the others are in shade.
    float facing = 0.62 - 0.38 * d.y / max(r, 0.5);
    return light * facing * (1.0 - smoothstep(0.80, 1.0, r / reach));
}
// Clip w of the captured scene at a point of the view, and 1 for a sprite.
// Anything beyond limit is as good as nothing.
vec2 SceneDistance(vec2 uv, float limit)
{
    float depth = textureLod(sceneDepth, uv, 0.0).r;
    float scale = depth * 2.0 - 1.0 - sceneRange.y;
    float distance = sceneRange.x > 0.5 ? depth * (16777215.0 / 4096.0) : sceneRange.z / scale;
    // Sprites only ever stand farther away than this, so most steps end here.
    if (distance > limit) return vec2(distance, 0.0);
    float sprite = step(0.5, textureLod(sceneSprites, uv, 0.0).r);
    // They are drawn closer than they stand, to win against the terrain.
    if (sceneRange.x < 0.5) distance += sprite * sceneRange.w / scale;
    return vec2(distance, sprite);
}
// What stands behind a puddle, upside down in it, or alpha 0 for open sky. The
// camera looks down so steeply that a true mirror would hardly show anything,
// so this one follows the art: whatever rises from the ground behind the
// puddle is turned over where it meets the ground, as the game's own
// reflections are. Sprites and trees face the camera, so all of one is about
// as far away as the ground it stands on; that finds its foot.
vec4 PuddleMirror(vec3 point, vec2 shift)
{
    if (sceneReady == 0) return vec4(0.0);
    vec2 away = normalize(worldFromClip[2].xz);
    vec3 base = sceneFromWorld * (point - sceneOffset);
    vec3 stride = sceneFromWorld * vec3(away.x, 0.0, away.y);
    vec2 start = base.xy / base.z;
    float previous = 0.0;
    for (int i = 1; i <= 24; i++) {
        float far = float(i) + 0.03 * float(i * i);
        vec3 foot = base + stride * far;
        vec2 ndc = start + (foot.xy / foot.z - start) * 2.0;
        if (ndc.y >= 1.0) break;
        vec2 found = SceneDistance(sceneView.xy + (ndc * 0.5 + 0.5) * sceneView.zw, foot.z);
        float distance = found.x;
        // In front of its foot's ground, but not in front of the puddle.
        if (distance <= foot.z && distance > base.z - 2.0) {
            // Its foot, more exactly than the steps find it.
            // Frames leave about two rows empty below a sprite's feet.
            float exact = clamp((distance - base.z) / max(stride.z, 0.001), previous, far) + found.y * 1.5;
            foot = base + stride * exact;
            ndc = start + (foot.xy / foot.z - start) * 2.0;
            vec2 uv = sceneView.xy + (ndc * 0.5 + 0.5) * sceneView.zw;
            uv += shift * vec2(sceneView.z / 256.0, sceneView.w / 192.0);
            return vec4(textureLod(sceneColor, uv, 0.0).rgb, (1.0 - smoothstep(20.0, 40.0, far) * 0.6) * mix(0.78, 1.0, found.y));
        }
        previous = far;
    }
    return vec4(0.0);
}

float ArenaLuma(vec3 c)
{
    return dot(c, vec3(0.25, 0.5, 0.25));
}
// Fractal value noise in 0..1.
float ArenaFbm(vec2 p, int octaves)
{
    float sum = 0.0, weight = 0.5, total = 0.0;
    for (int i = 0; i < octaves; i++) {
        sum += ValueNoise(p, 1.0) * weight;
        total += weight;
        p = p * 2.03 + vec2(17.3, 9.1);
        weight *= 0.5;
    }
    return sum / total;
}
// The mean color of a row of the polygon's texture. An arena's ground
// texture is a gradient from the horizon (its first row) towards the camera,
// with streaks along it that only read at the DS's resolution.
vec3 ArenaRow(int row)
{
    ivec2 size = textureSize(myTexture, 0);
    row = clamp(row, 0, size.y - 1);
    vec3 sum = vec3(0.0);
    for (int k = 0; k < 8; k++)
        sum += texelFetch(myTexture, ivec2((k * size.x + size.x / 2) / 8, row), 0).rgb;
    return sum / 8.0;
}
// That gradient at a texture coordinate, smooth between rows. The texture
// repeats, but its first and last rows (the horizon and the ground nearest
// the camera) do not blend into each other.
vec3 ArenaGradient(float t)
{
    float y = fract(t) * float(textureSize(myTexture, 0).y) - 0.5;
    float f = fract(y);
    int row = int(floor(y));
    // Catmull-Rom through the rows' means: no creases where rows meet.
    vec3 a = ArenaRow(row - 1), b = ArenaRow(row), c = ArenaRow(row + 1), d = ArenaRow(row + 2);
    vec3 color = b + 0.5 * f * (c - a + f * (2.0 * a - 5.0 * b + 4.0 * c - d + f * (3.0 * (b - c) + d - a)));
    return clamp(color, vec3(0.0), vec3(1.0));
}
// The polygon's texture through a cubic B-spline, which rounds its texels
// into smooth gradients instead of blocks. Wraps like a repeating texture.
vec4 ArenaSmoothTexel(vec2 uv)
{
    ivec2 size = textureSize(myTexture, 0);
    vec2 p = uv * vec2(size) - 0.5;
    vec2 f = fract(p);
    ivec2 corner = ivec2(floor(p)) - 1;
    vec2 w[4] = vec2[4]((1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0,
        (1.0 + 3.0 * f + 3.0 * f * f - 3.0 * f * f * f) / 6.0, f * f * f / 6.0);
    vec4 sum = vec4(0.0);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            ivec2 c = corner + ivec2(x, y);
            c = ivec2(mod(vec2(c), vec2(size)));
            sum += texelFetch(myTexture, c, 0) * (w[x].x * w[y].y);
        }
    return sum;
}
// How a detail texture's texel differs from the texture's mean color, at a
// world position. Two copies, one turned a quarter and shifted, trade places
// across large patches, which hides the texture's repeat.
vec3 ArenaDetail(sampler2D detail, vec3 mean, vec2 p, float size)
{
    vec2 uv = p / size;
    vec3 a = texture(detail, uv).rgb;
    vec3 b = texture(detail, vec2(-uv.y, uv.x) + vec2(0.37, 0.61)).rgb;
    return mix(a, b, smoothstep(0.42, 0.58, ValueNoise(p + 31.0, size * 0.85))) - mean;
}
// How much of a detail texture shows on a color: less on dark ground, and
// none on black, so that it fades with the arena when a move darkens it.
float ArenaDetailWeight(vec3 c)
{
    float luma = ArenaLuma(c);
    return min(0.40 + luma, luma * 4.0);
}
// The lightest of the rows of the polygon's texture, a sky: what lights its
// clouds, which then darken with it when a move fades the arena.
vec3 ArenaSkyLight()
{
    ivec2 size = textureSize(myTexture, 0);
    vec3 light = vec3(0.0);
    for (int k = 0; k < 8; k++) {
        int y = (k * size.y + size.y / 2) / 8;
        vec3 row = (texelFetch(myTexture, ivec2(size.x / 4, y), 0).rgb + texelFetch(myTexture, ivec2(size.x * 3 / 4, y), 0).rgb) * 0.5;
        if (ArenaLuma(row) > ArenaLuma(light))
            light = row;
    }
    return light;
}
// Where a platform's patch ends when grass grows around it, as a share of
// its radius: a ragged line instead of the model's round rim.
float ArenaPatchEdge(vec2 p)
{
    return arena[5].w + (ValueNoise(p, 1.3) - 0.5) * 0.10 + (ValueNoise(p + 9.0, 0.45) - 0.5) * 0.05;
}
// How much light the arena's shadows leave at a point of the ground: each is
// dark around its middle and fades out to its rim. Where shadows overlap the
// darker one shows.
float ArenaShadowLight(vec2 p)
{
    float shade = 0.0;
    for (int i = 0; i < arenaShadowCount; i++) {
        vec4 place = arenaShadow[i * 2], size = arenaShadow[i * 2 + 1];
        vec2 d = p - place.xy;
        vec2 e = vec2(dot(d, place.zw), dot(d, vec2(-place.w, place.z))) * size.xy;
        float r = length(e);
        if (r < 1.0)
            shade = max(shade, (1.0 - smoothstep(0.42, 1.0, r)) * size.z);
    }
    return 1.0 - shade;
}
// How much cloud covers a point of the cloud layer.
float ArenaCloud(vec2 p, float cover)
{
    float low = mix(0.60, 0.36, cover);
    return smoothstep(low, low + 0.20, ArenaFbm(p, 4));
}
// How far the wind bends grass at a world position: slow gusts that travel
// with the wind, and a quicker flutter.
float ArenaSway(vec2 p)
{
    vec2 wind = arena[0].yz;
    float time = arena[0].x;
    float gust = ValueNoise(p - wind * time * 5.0, 9.0);
    return (gust * gust * 1.6 + 0.12 * sin(time * 3.1 + p.x * 1.7 + p.y * 2.3)) * arena[0].w;
}

// How far a point is from the nearer platform that shows, in its radii.
float ArenaPlatformReach(vec2 p)
{
    float d = 1e9;
    for (int i = 0; i < 2; i++)
        if (arena[3 + i].w > 0.5)
            d = min(d, length(p - arena[3 + i].xy) / arena[3 + i].z);
    return d;
}

// The bright edge of both outdoor textures meets at the horizon. Keep
// its color through day/night palettes and moves that fade the arena.
vec3 ArenaPixelHaze(vec3 c)
{
    float white = min(c.r, min(c.g, c.b));
    return c * mix(vec3(1.0), vec3(0.55, 0.83, 0.97), smoothstep(0.28, 1.0, white));
}

// A bank of rounded lobes with a flat base. Sample the whole silhouette
// on a coarse grid fixed to the sky cylinder, including around its seam.
vec3 ArenaPixelSky(vec3 sky, vec3 world, float height, float time)
{
    vec3 c = sky;
    if (height <= 0.0)
        return c;
    float angle = atan(world.x, -world.z) / 6.2831853;
    float x = floor(fract(angle + time / 720.0) * 1536.0);
    float y = floor(height * 2.8);
    float cloud = 0.0;
    for (int layer = 0; layer < 2; layer++) {
        float u = x + float(layer) * 32.0;
        uint seed = HashCell(ivec2(int(u / 64.0) % 24, layer + 13));
        float width = 0.80 + float(seed & 7u) * 0.055;
        float base = float(layer * 10 + 1) + float((seed >> 3) & 7u);
        vec2 p = vec2(mod(u, 64.0) - 32.0, y - base);
        p.x /= width;
        if (p.y < 0.0 || float((seed >> 6) & 15u) > 24.0 * arena[2].y)
            continue;
        // Vary the leading edge and keep the lower puffs distinct.
        if ((seed & 256u) != 0u)
            p.x = -p.x;
        float dome = 5.0 + float((seed >> 10) & 3u);
        float shoulder = 4.0 + float((seed >> 12) & 3u);
        float edge = min(length(p - vec2(-4, 4)) - dome, length(p - vec2(6, 3)) - shoulder);
        edge = min(edge, length(p - vec2(-13, 1)) - 4.8);
        edge = min(edge, length(p - vec2(12, 1)) - 3.8);
        if (edge < 0.0 || (abs(p.x) < 19.0 && p.y < 3.0))
            cloud = max(cloud, p.y < 2.0 ? 0.36 : (p.y < 4.0 && edge < -1.0 ? 0.60 : 0.88));
    }
    if (cloud > 0.0)
        c = mix(c, ArenaSkyLight(), cloud);
    return c;
}

// Wrap both ridges on the same pixel grid as the clouds. Low, distant
// hills share the sky light. A darker, scalloped treeline sits in front.
vec3 MeadowSky(vec3 world, float time)
{
    vec3 light = ArenaSkyLight();
    float y = floor(max(world.y, 0.0) * 2.8);
    float angle = floor(atan(world.x, -world.z) * 1536.0 / 6.2831853) * (6.2831853 / 1536.0);
    float ridge = 9.0 + 3.2 * sin(angle * 13.0) + 1.8 * cos(angle * 29.0) + sin(angle * 6.0);
    float hill = 5.0 + 1.8 * sin(angle * 18.0 + 0.5) + cos(angle * 31.0);
    float trees = 1.5 + 2.0 * sin(angle * 15.0 - 1.0) + 1.4 * abs(sin(angle * 113.0));
    if (y < trees)
        return light * mix(vec3(0.26, 0.57, 0.51), vec3(0.39, 0.68, 0.54), step(trees - 1.0, y));
    if (y < hill)
        return light * mix(vec3(0.49, 0.74, 0.65), vec3(0.38, 0.67, 0.63), smoothstep(0.0, 7.0, y));
    if (y < ridge)
        return light * mix(vec3(0.69, 0.83, 0.83), vec3(0.47, 0.63, 0.80), smoothstep(3.0, 14.0, y));
    float high = smoothstep(2.0, 33.0, world.y * 2.8);
    vec3 sky = mix(vec3(0.99, 0.92, 0.82), vec3(0.43, 0.78, 0.95), smoothstep(0.09, 0.54, high));
    sky = mix(sky, vec3(0.25, 0.51, 0.85), smoothstep(0.48, 1.0, high));
    return ArenaPixelSky(sky * light, world, world.y - 2.4, time);
}

// The field, grass cards and clearings share a cool shaded green and a
// warmer, sunlit midtone. The original ground's first row carries its fade.
vec3 MeadowTurf(vec2 p)
{
    float distance = length(p);
    float patchTone = ValueNoise(p, 5.0) * 0.68 + ValueNoise(p, 1.4) * 0.32;
    vec3 green = mix(vec3(0.10, 0.50, 0.41), vec3(0.55, 0.76, 0.35), patchTone);
    green = mix(green, vec3(0.60, 0.79, 0.43), 0.68 * smoothstep(9.0, 38.0, distance));
    return mix(green, vec3(0.43, 0.70, 0.51), smoothstep(36.0, 80.0, distance));
}

// Bend reflections with the same swell that shades the sea.
float ArenaSwell(vec2 p, float tick)
{
    return ValueNoise(p * vec2(0.20, 0.85) + vec2(tick * 0.23, 0.0), 1.0);
}

// Layer flat cool bands over the water palette. Short dashes move on
// stepped frames, fading before they become subpixel at the horizon.
vec3 ArenaPixelSea(vec3 water, vec2 p, float reach, float time)
{
    float tick = floor(time * 8.0) / 8.0;
    vec3 sky = ArenaRow(0);
    vec3 light = mix(sky, vec3(ArenaLuma(sky)), 0.6);
    float visibility = 1.0 - smoothstep(0.22, 0.58, reach);
    float wave = ArenaSwell(p, tick);
    vec3 c = mix(water * vec3(0.38, 0.82, 0.96), light * vec3(0.14, 0.62, 0.92), 0.48);
    c *= 1.0 + (step(0.36, wave) + step(0.72, wave) - 1.0) * 0.10 * visibility;
    c = mix(c, ArenaPixelHaze(sky), smoothstep(0.28, 1.0, reach) * 0.80);
    vec2 grid = vec2(p.x / 5.0, p.y / 1.3);
    grid.x += floor(grid.y) * 0.47;
    uint seed = HashCell(ivec2(floor(grid)));
    float phase = tick * 1.8 + float(seed & 31u);
    vec2 dash = fract(grid) - vec2(0.5 + 0.13 * sin(phase), 0.25 + float((seed >> 5) & 7u) * 0.07);
    if ((seed & 256u) != 0u && abs(dash.x) < 0.13 + 0.10 * sin(phase) && abs(dash.y) < 0.053)
        c = mix(c, light * vec3(0.72, 0.98, 1.0), 0.58 * visibility);

    // Interrupted rings around swimmers or the rim of a solid platform.
    for (int i = 0; i < 2; i++) {
        vec4 platform = arena[3 + i];
        if (platform.w < 0.5)
            continue;
        vec2 delta = (p - platform.xy) / platform.z;
        float d = length(delta);
        float start = platform.w > 1.5 ? 0.26 : 1.0;
        float pulse = fract(tick * 0.45 + float(i) * 0.5);
        float r = d - start;
        if (r < 0.0 || r > 0.75)
            continue;
        float arc = sin(atan(delta.y, delta.x) * 5.0 + tick);
        if (r < 0.07 || (abs(r - pulse * 0.7) < 0.035 && arc > -0.5))
            c = mix(c, light, r < 0.07 ? 0.78 : 0.68 * (1.0 - pulse));
    }
    return c;
}

// Ground painted under a tree stump: anything but the stump's reds and browns.
bool StumpDisc(vec4 c)
{
    return c.a > 0.0 && c.r < max(c.g, c.b) - 0.02;
}

// Low tide leaves a darker band of sand between the foam and the palms.
// Quantize the wave clock like the pixel sea and draw broad, broken crests.
vec3 BeachFloor(vec2 p, float reach, float time, float band)
{
    vec3 sand = mix(vec3(0.94, 0.72, 0.42), vec3(1.0, 0.91, 0.68), band);
    if (reach < 0.39) return sand;
    float t = floor(time * 8.0) / 8.0;
    float along = atan(p.x, -p.y);
    float shore = reach - 0.55 + 0.035 * sin(11.0 * along) + 0.016 * cos(29.0 * along);
    float water = shore + 0.038 * sin(1.6 * t + 3.0 * along) + 0.009 * sin(46.0 * along - t);
    if (water < 0.0)
        return mix(sand, vec3(0.83, 0.69, 0.53), smoothstep(-0.09, -0.035, shore));
    float depth = floor(smoothstep(0.0, 0.44, water) * 7.0) / 7.0;
    vec3 sea = mix(vec3(0.44, 0.91, 0.84), vec3(0.12, 0.75, 0.79), depth);
    float crest = fract(water * 7.0 + t * 0.20);
    float glint = sin(73.0 * along + 3.0 * t) + sin(39.0 * along - 2.0 * t);
    if (water < 0.025 || (crest < 0.14 && glint > 0.3))
        return vec3(0.94, 1.0, 0.95);
    return sea;
}

const int SIM_ARENA_SCENE_COURT = 64;

// The camera can pull outside the room during a send-out. Always look
// through the near side to the far side of each fixed cylinder.
bool RoomWallCoord(vec3 ray, float radius, out vec2 uv)
{
    float along = dot(cameraWorld.xz, ray.xz);
    float across = dot(cameraWorld.xz, vec2(-ray.z, ray.x));
    float chordSq = radius * radius - across * across;
    float distanceToWall = sqrt(max(0.0, chordSq)) - along;
    vec3 hit = cameraWorld + ray * max(0.0, distanceToWall);
    uv = vec2((atan(hit.x, -hit.z) + 0.37) * (3072.0 / 6.2831853), hit.y * 15.75);
    return chordSq >= 0.0 && distanceToWall > 0.0;
}

vec3 RoomWall(vec2 p, int scene, float time)
{
    ivec2 at = ivec2(int(floor(p.x + 3072.0)) % 3072, clamp(p.y, 0.0, 127.0));
    vec3 color = texelFetch(arenaTexture2, at, 0).rgb;
    // The light from the windows falls off in the recesses beside each pillar.
    float bay = abs(mod(p.x + 64.0, 128.0) - 64.0);
    float side = smoothstep(30.0, 49.0, bay) * (1.0 - smoothstep(49.0, 59.0, bay));
    color *= (1.0 - 0.26 * side) * (0.72 + 0.28 * smoothstep(0.0, 37.0, p.y));
    float tick = floor(time * 8.0) / 8.0;
    if (scene == 12 && color.b > 0.88 && color.r > 0.85) {
        color *= 0.85 + 0.15 * sin(3.0 * tick + floor(p.x));
    } else if (scene == 14 && abs(mod(p.x + 384.0, 768.0) - 384.0) > 64.0) {
        float lamp = bay - 36.0;
        float glow = 1.0 - smoothstep(5.0, 30.0, length(vec2(lamp, p.y - 69.0)));
        color += vec3(0.24, 0.11, 0.03) * glow * (0.8 + 0.2 * sin(tick * 4.0 + p.x * 0.06));
    } else if (scene == 15 && color.g > 0.78) {
        float scan = fract(p.y / 96.0 - tick * 0.45);
        color += vec3(0.4, 0.16, 0.05) * smoothstep(0.76, 1.0, scan);
    }
    return color;
}

float RoomLine(float d, float halfWidth)
{
    float aa = max(fwidth(d) * 0.55, 0.001);
    return 1.0 - smoothstep(halfWidth - aa, halfWidth + aa, abs(d));
}

// A tiled court with a brass centre and two lights chasing each other
// around the inlaid rails. Keep the crossbar aligned with the entrance.
vec3 ChampionCourt(vec2 p, float r, float joint, float time)
{
    vec3 graphite = vec3(0.16, 0.16, 0.18);
    vec3 stone = vec3(0.36, 0.36, 0.38);
    vec3 c = mix(stone, graphite, smoothstep(11.9, 12.1, r));
    c += 0.045 * RoomLine(joint - 0.5, 0.046);
    vec2 studs = abs(fract(p / 0.94) - 0.5);
    vec3 gold = mix(vec3(0.96, 0.91, 0.57), vec3(0.65, 0.61, 0.26), smoothstep(0.4, 4.0, r));
    gold *= 1.0 - 0.12 * RoomLine(max(studs.x, studs.y), 0.16);
    c = mix(c, gold, 1.0 - smoothstep(3.9, 4.1, r));

    float rail = min(abs(r - 12.0), abs(r - 4.0));
    float bar = max(abs(p.y), abs(r - 8.0) - 4.0);
    float d = min(rail, bar);
    float pulse = dot(p / max(r, 0.001), vec2(cos(time * 0.8), sin(time * 0.8)));
    pulse *= pulse;
    float bright = smoothstep(0.55, 1.0, pulse);
    if (bar < rail) bright = smoothstep(0.4, 1.0, cos(r * 0.95 - time * 2.4));
    vec3 light = mix(vec3(0.08, 0.39, 0.37), vec3(0.0, 0.94, 0.81), bright);
    c = mix(c, vec3(0.11, 0.17, 0.18), RoomLine(d, 0.68));
    c = mix(c, light * 0.65, RoomLine(d, 0.43));
    c = mix(c, light, RoomLine(d, 0.23));
    return c + light * 0.14 * (1.0 - smoothstep(0.0, 1.3, d));
}

// Local axes line up with the centre of the rear wall.
const mat2 roomAxes = mat2(0.93233, 0.36162, -0.36162, 0.93233);

const vec2 liftHalfSize = vec2(2.7, 3.0);

float LiftEdge(vec2 p)
{
    vec2 d = abs(p) - liftHalfSize;
    return max(max(d.x, d.y), d.x + d.y + 0.48);
}

vec3 LiftPlatform(vec3 ray, vec3 color)
{
    // Intersect the horizontal deck just above the floor, then the short
    // silver skirt between the deck and the tiles.
    vec2 stepXZ = roomAxes * ray.xz / ray.y;
    if (stepXZ.y <= 0.0) return color;
    vec2 base = roomAxes * cameraWorld.xz - stepXZ * cameraWorld.y + vec2(0.0, 28.0);
    vec2 rise = stepXZ * 0.28;
    vec2 top = base + rise;
    float edge = LiftEdge(top);
    if (edge < 0.0) {
        vec2 st = vec2(0.5) + vec2(0.5, -0.5) * top / liftHalfSize;
        vec3 deck = texelFetch(arenaTexture2, ivec2(st * 64.0) + ivec2(64, 128), 0).rgb;
        return deck * (1.0 - 0.35 * smoothstep(0.48, 1.0, st.y));
    }
    const vec3 silver = vec3(0.54, 0.55, 0.56);
    float bottom = LiftEdge(base);
    if (bottom < 0.0) {
        float depth = edge / (edge - bottom);
        return silver * (depth < 0.2 ? 1.14 : depth < 0.7 ? 0.92 : 0.72);
    }
    // Only the vertical lip is visible in the polished floor.
    float reflection = 1.0 - smoothstep(-0.4, 0.4, LiftEdge(base - rise));
    color *= 0.5 + 0.5 * smoothstep(0.0, 0.65, bottom);
    return mix(color, silver, reflection * arena[7].x * 0.6);
}

vec3 RoomFloor(vec2 p, int scene, float time)
{
    p = roomAxes * p;
    float r = length(p);
    vec2 grid = p / 3.8;
    if (scene == 13) grid = vec2(p.x + p.y, p.x - p.y) / 5.2;
    if (scene == 14) {
        grid = p / vec2(7.5, 1.3);
        grid.x += mod(floor(grid.y), 2.0) * 0.5;
    }
    vec2 edge = abs(fract(grid) - 0.5);
    float joint = max(edge.x, edge.y);
    float stone = float(HashCell(ivec2(floor(grid))) & 255u) / 255.0;
    float seam = RoomLine(0.5 - joint, 0.006);
    float ring = RoomLine(r - 12.0, 0.10) + RoomLine(r - 12.55, 0.032);
    vec3 brass = vec3(0.95, 0.68, 0.31);
    vec3 c;
    if (scene == SIM_ARENA_SCENE_COURT) {
        c = ChampionCourt(p, r, joint, time);
    } else if (scene == 12) {
        c = mix(vec3(0.23, 0.16, 0.43), vec3(0.47, 0.28, 0.69), 1.0 - smoothstep(2.0, 22.0, r));
        // A brass orrery inlaid with four-pointed stars.
        float orbit = RoomLine(r - 8.0, 0.045) + RoomLine(r - 8.28, 0.03);
        float spoke = sin(atan(p.y, p.x) * 8.0);
        float star = abs(r - 12.0) + abs(spoke) * 2.0;
        c = mix(c, brass, clamp(0.65 * ring + orbit * 0.48 + 1.0 - smoothstep(0.68, 0.82, star), 0.0, 1.0));
    } else if (scene == 13) {
        float check = mod(floor(grid.x) + floor(grid.y), 2.0);
        c = mix(vec3(0.43, 0.29, 0.20), vec3(0.51, 0.36, 0.22), check);
        float corner = edge.x + edge.y;
        c = mix(c, brass, 0.6 * RoomLine(joint - 0.455, 0.008) + 0.75 * smoothstep(0.83, 0.87, corner));
        c = mix(c, vec3(0.09, 0.26, 0.27), smoothstep(0.88, 0.94, corner));
        c = mix(c, brass, 0.8 * ring);
    } else if (scene == 14) {
        c = mix(vec3(0.32, 0.105, 0.16), vec3(0.58, 0.21, 0.17), stone * 0.6 + 0.32);
        float grain = ValueNoise(p * vec2(0.6, 8.0), 2.0);
        c += vec3(0.08, 0.045, 0.02) * (grain - 0.5);
        c *= 1.0 - 0.43 * RoomLine(r - 12.25, 0.55);
        c = mix(c, brass, 0.65 * ring);
    } else if (scene == 15) {
        c = vec3(0.28, 0.31, 0.37) + 0.045 * stone;
        c *= 1.0 - 0.38 * RoomLine(joint - 0.48, 0.019);
        float octagon = max(max(abs(p.x), abs(p.y)), dot(abs(p), vec2(0.707107)));
        float rail = RoomLine(octagon - 11.6, 0.28);
        c *= 1.0 - 0.65 * rail;
        c += vec3(0.08, 0.65, 0.85) * RoomLine(octagon - 11.6, 0.095);
        c += vec3(0.02, 0.11, 0.16) * (1.0 - smoothstep(0.0, 0.64, abs(octagon - 11.6)));
        c += vec3(0.12, 0.18, 0.21) * smoothstep(0.42, 0.46, min(edge.x, edge.y));
    } else {
        c = mix(vec3(0.65, 0.67, 0.77), vec3(0.85, 0.84, 0.86), 1.0 - smoothstep(2.0, 24.0, r));
        c = mix(c, vec3(0.26, 0.29, 0.45), smoothstep(0.88, 0.93, edge.x + edge.y));
        float runner = abs(p.x);
        vec3 carpet = mix(vec3(0.50, 0.10, 0.21), vec3(0.76, 0.21, 0.30), smoothstep(0.0, 1.8, runner));
        carpet = mix(carpet, brass, RoomLine(runner - 1.74, 0.075) + RoomLine(runner - 1.49, 0.023));
        c = mix(c, carpet, (1.0 - smoothstep(1.95, 2.05, runner)) * smoothstep(11.9, 12.1, r));
        c = mix(c, vec3(0.23, 0.29, 0.47), 0.82 * RoomLine(r - 12.25, 0.32));
        c = mix(c, brass, 0.95 * ring);
    }
    float visible = 1.0 - smoothstep(0.07, 0.24, fwidth(joint));
    c *= 1.0 + (stone - 0.5) * 0.08 - 0.20 * seam * visible;
    // Broad pools of light, with longer streaks cast by the windows.
    float light = 1.0 - smoothstep(6.0, 25.0, r);
    if (scene == 13 || scene == 46) {
        float beam = sin(p.x * 0.90 + p.y * 0.38);
        c += vec3(0.13, 0.096, 0.043) * smoothstep(0.1, 0.9, beam) * smoothstep(1.0, 15.0, r);
    }
    return c * (0.81 + light * 0.21 - 0.29 * smoothstep(23.0, 31.0, r));
}

vec3 RoomSurface(vec3 world, int scene, float time)
{
    vec3 ray = world - cameraWorld;
    ray /= max(length(ray.xz), 0.0001);
    vec2 uv;
    RoomWallCoord(ray, 31.0, uv);
    vec3 color;
    if (uv.y >= 0.0) {
        color = RoomWall(uv, scene, time);
    } else {
        color = RoomFloor(world.xz, scene, time);
        float strength = arena[7].x * (1.0 - smoothstep(0.0, 185.0, -uv.y));
        if (strength > 0.0) {
            uv.y = -uv.y;
            vec2 blur = vec2(1.0, 2.0) + uv.y * vec2(0.038, 0.075);
            vec3 light = RoomWall(uv, scene, time) * 0.4;
            light += (RoomWall(uv - blur, scene, time) + RoomWall(uv + blur, scene, time)) * 0.3;
            color = mix(color, light, strength * 0.72);
        }
    }

    if (scene == SIM_ARENA_SCENE_COURT && ray.y < -0.001) {
        color = LiftPlatform(ray, color);
    }

    // A second, open ring holds a pair of pedestals in each wing. Read
    // cutout zero upside down below the floor for a matching reflection.
    const float fixtureRadius = 24.0;
    vec2 fixture;
    if (!RoomWallCoord(ray, fixtureRadius, fixture)) return color;
    float size = scene == SIM_ARENA_SCENE_COURT ? 6.7 : scene == 14 ? 3.5 : 4.2;
    float wing = mod(fixture.x + 384.0, 768.0) - 384.0;
    float arc = abs(wing) - (scene == SIM_ARENA_SCENE_COURT ? 240.0 : 221.0);
    if (scene == SIM_ARENA_SCENE_COURT && wing > 0.0) arc = -arc;
    vec2 st = vec2(arc * (fixtureRadius * 6.2831853 / 3072.0), fixture.y / 15.75) / size;
    if (abs(st.x) < 0.5 && abs(st.y) < 1.0) {
        ivec2 at = ivec2(vec2(st.x + 0.5, abs(st.y)) * 64.0) + ivec2(0, 128);
        vec4 object = texelFetch(arenaTexture2, at, 0);
        float opacity = st.y >= 0.0 ? 1.0 : arena[7].x * (1.0 + st.y);
        color = mix(color, object.rgb, object.a * opacity);
    }
    return color;
}

// Broken pools of sunlight beneath the forest canopy. The floor and
// leaves share the same pattern as the light moves through the clearing.
float ForestLight(vec2 p, float time)
{
    p += vec2(sin(time * 0.51), cos(time * 0.73)) * 0.25;
    float light = ValueNoise(p, 3.8) * 0.68 + ValueNoise(p, 0.87) * 0.32;
    return floor(smoothstep(0.39, 0.76, light) * 4.0) * 0.25;
}

void main()
{
    // Evaluate a common plane at the pixel position so coplanar triangles
    // agree on depth. Z stays affine; W is recovered from reciprocal clip W.
    float depth = gl_FragCoord.z;
    float reciprocalW = gl_FragCoord.w;
    if(any(notEqual(depthPlane, vec3(0.0)))) {
        vec2 ndc = (gl_FragCoord.xy - depthViewport.xy) * 2.0 / depthViewport.zw - 1.0;
        if (clipScaleX > 0.0) ndc.x /= clipScaleX;
        float planeDepth = dot(depthPlane, vec3(ndc, 1.0));
        if(useWBuffer == 1) reciprocalW = planeDepth;
        else depth = clamp(planeDepth * 0.5 + 0.5, 0.0, 1.0);
    }
    if(useWBuffer == 1) {
        depth = clamp((4096.0 / 16777215.0) / reciprocalW, 0.0, 1.0);
    }
    gl_FragDepth = depth;
    // The pixel's world position, when the field provides its camera.
    bool hasWorld = fieldWorld == 1 && reciprocalW > 0.0;
    vec3 world = vec3(0.0);
    if (hasWorld) {
        vec2 ndc = (gl_FragCoord.xy - depthViewport.xy) * 2.0 / depthViewport.zw - 1.0;
        if (clipScaleX > 0.0) ndc.x /= clipScaleX;
        float w = 1.0 / reciprocalW;
        world = worldFromClip * vec3(ndc * w, w) + worldFromClipOffset;
    }
    // Taken before any pixel is discarded: the derivatives of its neighbors
    // are undefined afterwards.
    float canopyLevel = 0.0;
    if (canopyLight.a > 0.0) {
        vec3 n = cross(dFdx(world), dFdy(world));
        canopyLevel = smoothstep(0.90, 0.98, abs(n.y) / max(length(n), 1e-12));
    }
    float fogDepth = depth * 2.0 - 1.0;
    // Field geometry and arena scenery. Characters also use 3D polygons.
    bool scenery = fieldSurface == 1 || (fieldEffectMode >= 30 && fieldEffectMode <= 34);
#ifdef SIM_PACK_MATERIAL
    vec3 surfaceNormal = cross(dFdx(world), dFdy(world));
    surfaceNormal /= max(length(surfaceNormal), 1e-12);
    if (dot(surfaceNormal, cameraWorld - world) < 0.0) surfaceNormal = -surfaceNormal;
#endif
    vec4 fragInColor = weightedColor / colorWeight;
    // The division can leave opaque polygons just below 1, and the opaque pass
    // would drop those pixels.
    if (fragInColor.a > 0.999) fragInColor.a = 1.0;
    vec4 shadedColor;
    vec4 texel = vec4(1.0);
    // Scenery cards carry their tile index in the floor UVs. Only the
    // cutout atlas can mask them, even on a transparent scrolling floor.
    bool arenaCard = fieldEffectMode == 33 && fieldEffectPhase > 0.5 && hasWorld && arenaScenery.x > 0.0;
    if (useTexture == 1 && !arenaCard) {
        texel = texture(myTexture, fragTexCoord);
        shadedColor = polygonMode == 0 ? texel * fragInColor : texel;
        // Cast shadows blur past the sprite's outline; see mode 23.
        if( shadedColor.a <= 0.0 && fieldEffectMode != 23 && fieldEffectMode != 35) {
            discard;
        }
    } else {
        shadedColor = fragInColor;
    }
    vec3 emitted = vec3(0.0);
    vec3 waterGlow = vec3(0.0);
    float waterLight = 0.0;
    if ((fieldEffectMode > 0 && fieldEffectMode <= 7) || fieldEffectMode == 17 || fieldEffectMode == 24 || fieldEffectMode == 36 || fieldEffectMode == 37
        || (fieldEffectMode >= 40 && fieldEffectMode <= 42)) {
        vec2 p = fragTexCoord * 2.0 - 1.0;
        float radius = length(p);
        float opacity = 0.0;
        vec3 tone = fragInColor.rgb;
        if (fieldEffectMode == 1) {
            // Soft, compact contact shadow with a dense center and feathered edge.
            opacity = (1.0 - smoothstep(0.42, 1.0, radius)) * fieldEffectPhase;
        } else if (fieldEffectMode == 2) {
            float ring = 1.0 - smoothstep(0.045, 0.12, abs(radius - 0.70));
            opacity = ring * 0.55 * pow(1.0 - clamp(fieldEffectPhase,0.0,1.0), 2.0);
        } else if (fieldEffectMode == 3) {
            // Open water. Texture coordinates are world positions in tiles;
            // work on the DS pixel grid so the light matches the pixel art.
            ivec2 pixel = ivec2(floor(fragTexCoord * 16.0));
            vec2 w = (vec2(pixel) + 0.5) / 16.0;
            float t = fieldEffectPhase;
            // Slow, soft light bands drifting across the surface.
            float bands = sin(w.x * 1.9 + t * 0.55 + 1.3 * sin(w.y * 1.1 + t * 0.35))
                * sin(w.y * 2.3 - t * 0.45 + 1.1 * sin(w.x * 0.9 - t * 0.30));
            float shimmer = smoothstep(0.30, 0.95, bands) * 0.12;
            // Sparse pixel sparkles: each 8x8 pixel cell may hold one, at a
            // random spot, twinkling in and fading out at its own time.
            ivec2 cell = pixel >> 3;
            uint h = uint(cell.x) * 1597334677u ^ uint(cell.y) * 3812015801u;
            h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
            ivec2 center = cell * 8 + 1 + ivec2(int(h & 7u) % 6, int((h >> 3) & 7u) % 6);
            ivec2 d = abs(pixel - center);
            float life = fract(t * 0.3 + float((h >> 6) & 1023u) / 1023.0 * 7.0);
            float twinkle = smoothstep(0.0, 0.08, life) * (1.0 - smoothstep(0.08, 0.30, life));
            float arm = twinkle > 0.6 ? 2.0 : 1.0;
            float star = d == ivec2(0) ? 1.0
                : ((d.x == 0 && float(d.y) <= arm) || (d.y == 0 && float(d.x) <= arm)) ? 0.55 : 0.0;
            float sparkle = ((h >> 16) & 255u) < 90u ? star * twinkle : 0.0;
            opacity = shimmer + sparkle * 0.85;
            // Rain drops on water and puddles.
            if (fieldWetness > 0.0)
                opacity += length(RainRipples(fragTexCoord * 16.0, mix(0.38, 0.78, rain.y)).xy) * 0.30 * clamp(fieldWetness, 0.0, 1.0);
        } else if (fieldEffectMode == 7) {
            opacity = exp(-dot(p,p) * 3.5) * fieldEffectPhase;
        } else if (fieldEffectMode == 17) {
            // Lighthouse beam: s runs from the lantern outwards, t across it.
            float along = (p.x + 1.0) * 0.5;
            opacity = pow(1.0 - along, 1.5) * exp(-p.y * p.y * 3.0) * smoothstep(0.0, 0.08, along) * fieldEffectPhase;
        } else if (fieldEffectMode == 24) {
            // Street light cone: s runs from the lamp head down to the road,
            // t across. It stays visible most of the way down, then dissolves
            // into the light pool it lands on.
            float along = (p.x + 1.0) * 0.5;
            opacity = (1.0 - 0.55 * along) * exp(-p.y * p.y * 2.5) * smoothstep(0.0, 0.06, along)
                * (1.0 - smoothstep(0.7, 1.0, along)) * fieldEffectPhase;
        } else if (fieldEffectMode == 36) {
            // Shaft of light through the canopy: s runs from the treetops
            // down, t across. Leaves split it into rays that come and go.
            float along = (p.x + 1.0) * 0.5;
            float rays = CanopyRays(p.y, world.x);
            opacity = smoothstep(0.0, 0.45, along) * (1.0 - smoothstep(0.62, 1.0, along))
                * (1.0 - smoothstep(0.35, 1.0, abs(p.y))) * (0.30 + 1.1 * rays) * fieldEffectPhase;
        } else if (fieldEffectMode == 37) {
            // Falling drop: t runs down it, from a fading tail to a bright head.
            float along = (p.y + 1.0) * 0.5;
            opacity = along * along * (1.0 - smoothstep(0.90, 1.0, along)) * (1.0 - smoothstep(0.35, 1.0, abs(p.x))) * fieldEffectPhase;
        } else if (fieldEffectMode == 40) {
            // Rings on water, on the DS pixel grid. The quad spans
            // SIM_DRIP_REACH pixels each way, and the phase is the ring's age.
            vec2 d = floor(p * 16.0) + 0.5;
            float light = DripRings(d, fieldEffectPhase, 16.0, true);
            tone = light > 0.0 ? tone : tone * vec3(0.05, 0.16, 0.26);
            opacity = clamp(abs(light) * (light > 0.0 ? 1.25 : 0.75), 0.0, 0.9);
        } else if (fieldEffectMode == 41) {
            // Stone where water drips: a damp patch around a small puddle,
            // SIM_DRIP_PUDDLE pixels each way. The phase is the time since the
            // last drop fell.
            vec2 d = floor(p * 10.0) + 0.5;
            vec2 spot = hasWorld ? floor(world.xz) : d;
            float edge = length(d * vec2(1.0, 1.3)) + 3.4 * (ValueNoise(spot, 6.0) - 0.5);
            float below = length((d + vec2(0.0, 1.0)) * vec2(1.0, 1.3)) + 3.4 * (ValueNoise(spot + vec2(0.0, 1.0), 6.0) - 0.5);
            float above = length((d - vec2(0.0, 1.0)) * vec2(1.0, 1.3)) + 3.4 * (ValueNoise(spot - vec2(0.0, 1.0), 6.0) - 0.5);
            const float shore = 5.4;
            if (edge < shore) {
                float light = DripRings(d, fieldEffectPhase, 9.0, false);
                // The wet stone shows through, darkest under the far bank. The
                // surface has a glint, which the rings break up.
                float x = d.x + sin(fieldTime * 0.7 + floor(d.y)) * 0.6 + light * 6.0;
                float glint = d.y == -1.5 ? step(abs(x + 1.5), 1.6) : d.y == -0.5 ? step(abs(x + 3.0), 1.1) : d.y == 1.5 ? step(abs(x - 2.0), 1.1) : 0.0;
                bool shaded = above >= shore;
                vec3 water = shaded ? vec3(0.03, 0.07, 0.12) : vec3(0.13, 0.25, 0.36);
                water *= 1.0 + 0.6 * min(light, 0.0);
                float shine = shaded ? 0.0 : clamp(max(light * 1.3, glint * 0.50), 0.0, 1.0);
                tone = mix(water, tone, shine);
                opacity = mix(0.60, 0.90, shine);
            } else {
                // The near bank catches a little light.
                bool lip = above < shore;
                tone = lip ? tone * 0.85 : vec3(0.02, 0.03, 0.05);
                opacity = lip ? 0.22 : 0.34 * (1.0 - smoothstep(shore, 9.0, edge));
            }
        } else if (fieldEffectMode == 42) {
            // Daylight falling in through an opening: s runs inwards from it,
            // t across. It spreads out and splits into faint moving rays.
            float along = (p.x + 1.0) * 0.5;
            float across = p.y / mix(0.42, 1.0, along);
            float rays = ValueNoise(vec2(across * 3.2 + 40.0, fieldTime * 0.16), 1.0);
            float side = 1.0 - smoothstep(0.30, 1.0, abs(across));
            opacity = side * exp(-2.1 * along) * (1.0 - smoothstep(0.55, 1.0, along)) * smoothstep(-0.03, 0.14, along)
                * (0.66 + 0.68 * rays) * fieldEffectPhase;
        } else {
            float life = clamp(min(fieldEffectPhase * 5.0, (1.0 - fieldEffectPhase) * 5.0), 0.0, 1.0);
            if (fieldEffectMode == 5) {
                float leaf = abs(p.x) + abs(p.y) * 1.5;
                opacity = (1.0 - smoothstep(0.60,1.0,leaf)) * life * 0.70;
            } else if (fieldEffectMode == 6) {
                opacity = exp(-dot(p,p) * 4.0) * life * 0.85;
            } else {
                opacity = (1.0 - smoothstep(0.15,1.0,radius)) * life * 0.55;
            }
        }
        shadedColor = vec4(tone, fragInColor.a * opacity);
        if (fieldEffectMode == 17 || fieldEffectMode == 24) emitted = fragInColor.rgb;
    }
    if (fieldEffectMode >= 30 && fieldEffectMode <= 33 && useTexture == 1 && hasWorld) {
        float time = arena[0].x;
        vec2 wind = arena[0].yz;
        vec3 tint = polygonMode == 0 ? fragInColor.rgb : vec3(1.0);
        int skyKind = int(arena[2].x + 0.5);
        bool meadow = skyKind == 4;
        int scene = int(arenaScenery.x);
        bool town = scene == 2 || scene == 3;
        bool room = (scene >= 12 && scene <= 15) || scene == 46 || scene == SIM_ARENA_SCENE_COURT;
        bool clouds = skyKind == 1 || skyKind == 3 || meadow;
        vec3 c = texel.rgb;
        float alpha = 1.0;
        if (scene == 18 && fieldEffectMode == 30) {
            // Keep the model's scrolling texture coordinates and colored tracks.
            float near = 1.0 - smoothstep(0.0, 0.8, length(world.xz) / arena[1].w);
            vec3 night = mix(vec3(0.035, 0.051, 0.157), vec3(0.055, 0.082, 0.215), near);
            c = night + texel.rgb * tint * 0.95;
            alpha = texel.a;
            tint = vec3(1.0);
        } else if (room && (fieldEffectMode == 30 || fieldEffectMode == 31)) {
            // The scrolling field under this room slopes away from the
            // platforms. Project the court onto their plane instead.
            if (scene == SIM_ARENA_SCENE_COURT && fieldEffectMode == 30 && world.y < cameraWorld.y - 0.001) {
                vec3 ray = world - cameraWorld;
                world = cameraWorld + ray * (-cameraWorld.y / ray.y);
            }
            c = RoomSurface(world, scene, time);
            tint = vec3(1.0);
            if (fieldEffectMode == 30) {
                float radius = length(world.xz);
                float court = 1.0 - smoothstep(16.0, 30.0, radius);
                vec3 marble = ArenaDetail(arenaTexture0, arenaMean[0], world.xz, arena[1].y);
                c += marble * arena[1].z * court;
                c *= 0.74 + 0.26 * smoothstep(0.98, 1.22, ArenaPlatformReach(world.xz));
            }
        } else if (fieldEffectMode == 30) {
            // The ground: its own colors, with the detail texture's texels
            // (as differences from their mean) on top, less of them on dark
            // ground and none towards the horizon's haze.
            int kind = int(arena[1].x + 0.5);
            float reach = length(world.xz) / max(arena[1].w, 1.0);
            float keep = 1.0 - smoothstep(0.40, 0.92, reach);
            if (scene != 0) {
                vec2 p = world.xz;
                float variation = ValueNoise(p, 6.0) * 0.72 + ValueNoise(p, 1.6) * 0.28;
                float band = floor(variation * 7.0) / 7.0;
                vec3 floorColor;
                if (town) {
                    // Offset courses of paving stones. Fade fine joints into the distance.
                    vec2 cell = p / vec2(3.2, 1.8);
                    vec2 width = fwidth(cell);
                    cell.x += floor(cell.y) * 0.5;
                    vec2 edge = abs(fract(cell) - 0.5);
                    vec2 seam = smoothstep(vec2(0.48, 0.465) - width * 0.55, vec2(0.48, 0.465) + width * 0.55, edge);
                    float joint = max(seam.x, seam.y);
                    float stone = float(HashCell(ivec2(floor(cell))) & 255u) / 255.0;
                    floorColor = scene == 2 ? vec3(0.78, 0.69, 0.61) : vec3(0.60, 0.51, 0.59);
                    floorColor += (stone - 0.5) * 0.10 - joint * 0.14 * (1.0 - smoothstep(0.06, 0.24, width.y));
                    floorColor += vec3(0.14, 0.10, 0.055) * (1.0 - keep);
                } else if (scene == 6) {
                    vec3 moss = mix(vec3(0.08, 0.28, 0.25), vec3(0.36, 0.59, 0.23), band);
                    floorColor = moss + vec3(0.36, 0.29, 0.075) * ForestLight(p, time);
                    floorColor = mix(vec3(0.22, 0.44, 0.28), floorColor, keep);
                } else if (scene == 9) {
                    float ripple = p.y * 1.8 + sin(p.x * 0.64 + p.y * 0.4) + variation * 4.0;
                    float crest = smoothstep(0.75, 1.0, sin(ripple)) * keep;
                    floorColor = mix(vec3(0.93, 0.59, 0.30), vec3(1.0, 0.84, 0.55), band);
                    floorColor += vec3(0.04, 0.055, 0.035) * crest;
                } else if (scene == 10) {
                    floorColor = BeachFloor(p, reach, time, band);
                } else if (scene == 19) {
                    float drift = ValueNoise(p * vec2(0.46, 1.2), 3.4);
                    float snow = floor((drift * 0.6 + variation * 0.4) * 6.0) / 6.0;
                    floorColor = mix(vec3(0.61, 0.75, 0.91), vec3(1.0, 1.0, 1.0), snow);
                } else if (scene == 7 || scene == 16) {
                    floorColor = scene == 7 ? vec3(0.67, 0.56, 0.49) : vec3(0.82, 0.55, 0.36);
                    floorColor += (band - 0.4) * 0.24;
                } else {
                    floorColor = scene == 5 ? mix(vec3(0.28, 0.15, 0.23), vec3(0.76, 0.37, 0.24), band)
                        : mix(vec3(0.16, 0.14, 0.32), vec3(0.30, 0.52, 0.68), band);
                    floorColor *= 0.74 + 0.26 * keep;
                    if (scene == 37) floorColor += vec3(0.19, 0.29, 0.30);
                }
                c = floorColor;
            } else if (meadow) {
                c = MeadowTurf(world.xz) * ArenaRow(0);
            } else {
                c = fieldEffectPhase < 0.5 ? ArenaGradient(fragTexCoord.y) : ArenaSmoothTexel(fragTexCoord).rgb;
                if ((clouds || skyKind == 2) && kind != 3)
                    c = mix(c, ArenaPixelHaze(c), smoothstep(0.40, 0.85, reach));
            }
            if (kind == 1 || kind == 2) {
                vec3 detail = ArenaDetail(arenaTexture0, arenaMean[0], world.xz, arena[1].y);
                if (kind == 2 && !town) {
                    // Slabs, each a shade of its own, with dark joints.
                    float slab = arena[1].y * 0.5;
                    vec2 cell = world.xz / slab;
                    vec2 joint = abs(fract(cell) - 0.5);
                    float width = max(0.012, fwidth(cell.x) + fwidth(cell.y));
                    float line = smoothstep(0.5 - width, 0.5 - width * 0.3, max(joint.x, joint.y));
                    float shade = float(HashCell(ivec2(floor(cell))) & 255u) / 255.0 - 0.5;
                    detail += shade * 0.05 - line * 0.16 * (1.0 - smoothstep(0.01, 0.06, width));
                }
                if (scene == 10)
                    detail *= 1.0 - smoothstep(0.4, 0.49, reach);
                c = max(c + detail * arena[1].z * keep * ArenaDetailWeight(c), vec3(0.0));
            } else if (kind == 3) {
                c = ArenaPixelSea(c, world.xz, reach, time);
            }
            // Polished slabs: light from above lies on them as a soft sheen
            // towards the far wall, each slab catching a little more or less.
            if (kind == 2 && arena[7].x > 0.0) {
                vec3 view = normalize(world - cameraWorld);
                vec3 mirrored = vec3(view.x, -view.y, view.z);
                float slabShade = float(HashCell(ivec2(floor(world.xz / (arena[1].y * 0.5)))) & 255u) / 255.0;
                float sheen = pow(max(dot(mirrored, normalize(vec3(0.0, 0.42, -0.91))), 0.0), 10.0);
                float graze = pow(1.0 - clamp(-view.y, 0.0, 1.0), 4.0);
                c += (c * 0.9 + 0.10 * ArenaDetailWeight(c)) * (sheen * 0.55 + graze * 0.30) * (0.80 + 0.40 * slabShade)
                    * min(arena[7].x * 3.0, 1.0);
            }
            // Clouds drift their shadows over open ground.
            if (clouds && kind != 3 && scene != 10) {
                float shadow = ArenaCloud(world.xz * 0.045 + wind * time * 0.035, arena[2].y);
                c *= 1.0 - 0.20 * shadow * keep;
            }
            // Carry the blue ice haze down over the distant edge of the floor.
            if (scene == 37)
                c = mix(c, vec3(0.39, 0.53, 0.66) / max(tint, vec3(0.45)), smoothstep(0.5, 0.98, reach));
            // A platform shades the ground around its rim, or, with grass
            // around it, the ground the grass stands on.
            for (int i = 0; i < 2; i++)
                if (arena[3 + i].w > 0.5) {
                    float d = length(world.xz - arena[3 + i].xy) / arena[3 + i].z;
                    if (arena[5].w > 0.0)
                        c *= 1.0 - 0.22 * (1.0 - smoothstep(arena[5].w, arena[5].w + 0.45, d));
                    else if (kind != 3)
                        c *= 1.0 - 0.24 * (1.0 - smoothstep(0.98, 1.25, d));
                }
        } else if (fieldEffectMode == 31) {
            // The sky: its own colors, smoothed. The camera looks down at the
            // arena, so what it shows of the sky is a low band of the wall
            // around the ground, and the clouds are banks along that wall,
            // drifting around it (phase 1: none, for what else stands there).
            // They are lit from above: their density a little further up
            // tells which side of a cloud a point is on.
            vec4 smoothTexel = ArenaSmoothTexel(fragTexCoord);
            c = smoothTexel.rgb;
            alpha = smoothTexel.a;
            float height = world.y - arena[2].z;
            if (scene != 0) {
                // A full turn of the sky drum, with the ground at row zero.
                float u = fract(atan(world.x, -world.z) / 6.2831853 + 0.5);
                float density = town || scene == 9 || scene == 16 ? 7.3 : scene == 7 ? 6.7 : 5.7;
                ivec2 at = ivec2(u * 3072.0, clamp(world.y * density, 0.0, 127.0));
                vec4 sampleColor = texelFetch(arenaTexture2, at, 0);
                vec3 panorama = sampleColor.rgb;
                if (scene == 18) {
                    tint = vec3(1.0);
                    if (sampleColor.a < 1.0)
                        panorama *= 0.78 + 0.28 * sin(time * 2.4 + sampleColor.a * 6.2831853);
                }
                if (scene == 37) panorama = mix(panorama, vec3(0.68, 0.93, 1.0), 0.45);
                c = panorama;
                alpha = 1.0;
            } else if (meadow && fieldEffectPhase < 0.5) {
                c = MeadowSky(world, time);
            } else if (clouds && fieldEffectPhase < 0.5) {
                if (skyKind == 3)
                    c = ArenaGradient(fragTexCoord.y);
                c = ArenaPixelSky(ArenaPixelHaze(c), world, height, time);
            } else if (skyKind == 2) {
                c = mix(c, ArenaPixelHaze(c), 0.62);
            }
        } else if (fieldEffectMode == 32) {
            // A platform: its texture smoothed, with the detail texture's
            // texels on top.
            vec4 smoothTexel = ArenaSmoothTexel(fragTexCoord);
            c = smoothTexel.rgb;
            alpha = smoothTexel.a;
            // Phase 1 replaces the stock sand model's green border with
            // packed ochre and a raised, irregular band of sunlit sand.
            if (fieldEffectPhase > 0.5) {
                float radius = ArenaPlatformReach(world.xz);
                float ripple = ValueNoise(world.xz, 0.46) - 0.5;
                float rim = radius + ripple * 0.095;
                if (rim > 0.97)
                    discard;
                vec3 sand = mix(vec3(1.0, 0.88, 0.63), vec3(0.90, 0.64, 0.34), smoothstep(0.28, 0.84, rim));
                sand += vec3(0.12, 0.14, 0.11) * step(0.79, rim) * (0.65 + ripple);
                sand *= mix(1.0, 0.72, smoothstep(0.86, 0.96, rim));
                c = sand * min(1.0, max(c.r, c.g) * 1.65) * (1.0 + ripple * 0.10);
            } else if (scene == 18) {
                float r = ArenaPlatformReach(world.xz);
                vec3 glass = mix(vec3(0.67, 0.86, 1.0), vec3(0.28, 0.25, 0.67), smoothstep(0.16, 0.91, r));
                glass *= 1.0 - 0.55 * smoothstep(0.82, 0.98, r);
                glass += vec3(0.19, 0.47, 0.63) * RoomLine(r - 0.73, 0.014);
                glass = mix(glass, vec3(1.0, 0.78, 0.39), RoomLine(r - 0.88, 0.026));
                glass += vec3(0.28, 0.29, 0.48) * RoomLine(r - 0.94, 0.012);
                // Gilt four-point stars at regular intervals on the glass.
                vec2 delta = world.xz - arena[3].xy;
                vec2 other = world.xz - arena[4].xy;
                if (arena[3].w < 0.5 || (arena[4].w > 0.5 && length(other) < length(delta)))
                    delta = other;
                float angle = dot(delta, delta) > 0.0 ? atan(delta.y, delta.x) : 0.0;
                float sector = abs(fract(angle * (12.0 / 6.2831853) + 0.5) - 0.5);
                float point = sqrt(abs(r - 0.80) * 9.0) + sqrt(sector * 5.0);
                glass = mix(glass, vec3(1.0, 0.89, 0.58), 1.0 - smoothstep(0.90, 1.12, point));
                c = mix(glass, c, arenaScenery.y);
                tint = vec3(1.0);
            } else if (scene == SIM_ARENA_SCENE_COURT) {
                float r = ArenaPlatformReach(world.xz);
                vec3 dais = mix(vec3(0.78, 0.77, 0.71), vec3(0.22, 0.25, 0.27), smoothstep(0.12, 0.88, r));
                dais = mix(dais, vec3(0.93, 0.81, 0.40), RoomLine(r - 0.66, 0.018));
                dais *= 1.0 - 0.42 * smoothstep(0.71, 0.76, r);
                dais += vec3(0.0, 0.28, 0.24) * (1.0 - smoothstep(0.0, 0.13, abs(r - 0.86)));
                dais = mix(dais, vec3(0.04, 0.83, 0.73), RoomLine(r - 0.86, 0.026));
                c = mix(dais, c, arenaScenery.y);
                tint = vec3(1.0);
            } else if (room) {
                float r = ArenaPlatformReach(world.xz);
                vec3 face = scene == 12 ? vec3(0.76, 0.49, 0.92) : scene == 13 ? vec3(0.98, 0.80, 0.46)
                    : scene == 14 ? vec3(0.91, 0.39, 0.28) : scene == 15 ? vec3(0.45, 0.68, 0.85)
                    : vec3(0.95, 0.91, 0.84);
                vec3 rim = scene == 15 ? vec3(0.35, 0.88, 1.0) : vec3(1.0, 0.78, 0.38);
                if (scene == 46)
                    rim = world.z < 0.0 ? vec3(0.32, 0.61, 0.94) : vec3(0.94, 0.25, 0.33);
                vec3 dais = mix(face * 1.14, face * 0.35, smoothstep(0.28, 1.0, r));
                dais = mix(dais, rim, RoomLine(r - 0.84, 0.023) + 0.6 * RoomLine(r - 0.72, 0.009));
                c = mix(c, dais, 0.90 * (1.0 - arenaScenery.y));
                tint = mix(tint, vec3(1.0), 0.6 * (1.0 - arenaScenery.y));
            } else if (scene == 19) {
                // Pick up the snowfield's cool shadows and the pink horizon on packed snow.
                float level = ArenaLuma(c);
                vec3 ice = mix(vec3(0.24, 0.39, 0.61), vec3(1.0, 0.95, 0.99), level);
                c = mix(c, ice, 0.86 * (1.0 - arenaScenery.y));
            } else if (scene == 4 || scene == 5) {
                // Pick up the local crystal light on the ledge, preserving its sculpted relief.
                vec3 light = scene == 4 ? vec3(0.69, 0.93, 1.20) : vec3(1.25, 0.81, 0.46);
                c = mix(c, light * ArenaLuma(c), 0.85 * (1.0 - arenaScenery.y));
            } else if (scene == 6 && arena[5].w > 0.0) {
                float rim = ArenaPlatformReach(world.xz) + 0.12 * (ValueNoise(world.xz, 0.6) - 0.5);
                vec3 clearing = mix(vec3(0.83, 0.85, 0.45), vec3(0.27, 0.57, 0.25), smoothstep(0.22, 0.78, rim));
                clearing += vec3(0.12, 0.09, 0.02) * ForestLight(world.xz, time);
                c = mix(clearing, c, arenaScenery.y);
            } else if (meadow && arena[5].w > 0.0 && c.g > c.r) {
                float rim = smoothstep(0.18, arena[5].w, ArenaPlatformReach(world.xz));
                c = mix(vec3(0.75, 0.86, 0.45), vec3(0.38, 0.69, 0.39), rim) * min(1.0, c.g * 1.4);
            }
            if (arena[5].x > 0.5) {
                vec3 detail = ArenaDetail(arenaTexture1, arenaMean[1], world.xz, arena[5].y);
                c = max(c + detail * arena[5].z * ArenaDetailWeight(c), vec3(0.0));
            }
            // With grass around it only the middle of the platform is drawn,
            // as a patch in the grass: its rim and outline would show
            // between the blades.
            if (arena[5].w > 0.0) {
                float d = 1e9;
                for (int i = 0; i < 2; i++)
                    if (arena[3 + i].w > 0.5)
                        d = min(d, length(world.xz - arena[3 + i].xy) / arena[3 + i].z);
                float edge = ArenaPatchEdge(world.xz);
                if (d > edge)
                    discard;
                c *= 1.0 - 0.22 * smoothstep(edge - 0.16, edge, d);
            }
        } else if (arenaCard) {
            // The whole part of s selects a cutout above the panorama.
            ivec2 at = ivec2(int(floor(fragTexCoord.x)) * 64, 128) + ivec2(fract(fragTexCoord) * 64.0);
            vec4 cutout = texelFetch(arenaTexture2, at, 0);
            if (cutout.a < 0.5) discard;
            // Caves and snow use unlit ground materials, which would turn these cards black.
            if (scene == 4 || scene == 5 || scene == 19 || scene == 37) {
                tint = vec3(1.0);
                if (scene == 37) cutout.rgb = mix(cutout.rgb, vec3(0.75, 0.96, 1.0), 0.47);
            }
            c = cutout.rgb;
            if (scene == 6 && fragTexCoord.x >= 8.0)
                c *= vec3(0.77, 0.85, 0.84) + vec3(0.40, 0.28, 0.15) * ForestLight(world.xz, time);
        } else {
            // A card of grass blades standing on the ground. The texture
            // coordinates carry, in s, the card's seed (whole part) and the
            // place across it, and in t the ground texture's row under the
            // card (whole part, less 32) and the height up it. The blades
            // take the ground's color there.
            float seed = floor(fragTexCoord.x);
            float across = fract(fragTexCoord.x);
            float up = fract(fragTexCoord.y);
            float sway = ArenaSway(world.xz);
            float soft = max(fwidth(fragTexCoord.x), 0.0005);
            // A tuft: blades that stand close at their feet and fan out,
            // each curving further the higher it gets. Of the blades over a
            // pixel the shortest is in front.
            const int blades = 9;
            float front = 2.0, tone = 0.0, height = 0.0, side = 0.0;
            for (int i = 0; i < blades; i++) {
                uint h = HashCell(ivec2(int(seed) * 7 + i, i * 13 + 5));
                float slot = (float(i) + 0.5) / float(blades);
                float foot = mix(0.5, slot, 0.50) + (float(h & 255u) / 255.0 - 0.5) * 0.06;
                float tall = 0.45 + 0.55 * float((h >> 8) & 255u) / 255.0;
                float lean = (slot - 0.5) * 0.32 + (float((h >> 16) & 255u) / 255.0 - 0.5) * 0.14 + sway * 0.04;
                float v = up / tall;
                if (v >= 1.0 || tall >= front)
                    continue;
                float halfWidth = (0.034 + 0.022 * float((h >> 24) & 255u) / 255.0) * (1.0 - pow(v, 1.8)) + 0.003;
                float x = across - (foot + lean * v * (0.35 + 0.65 * v));
                if (abs(x) < halfWidth + soft * 0.5) {
                    front = tall;
                    tone = float((h >> 4) & 255u) / 255.0;
                    height = v;
                    side = x / halfWidth;
                }
            }
            // A few tufts carry a small blossom, on the same swaying
            // card as the blades. Use the seed so it survives camera pans.
            uint flower = HashCell(ivec2(int(seed), 15));
            bool bloom = false;
            if (meadow && (flower & 7u) == 0u && soft < 0.075) {
                vec2 petal = abs(vec2(across - 0.51, up - 0.74) * vec2(23.0, 7.0));
                bloom = max(petal.x, petal.y) < 0.94 && min(petal.x, petal.y) < 0.46;
            }
            if (front > 1.5 && !bloom)
                discard;
            float tuft = float(HashCell(ivec2(int(seed), 91)) & 255u) / 255.0;
            if (meadow) {
                vec3 turf = MeadowTurf(world.xz);
                vec3 root = turf * vec3(0.48, 0.72, 0.93);
                vec3 leaf = turf + vec3(0.06, 0.09, 0.01) * tone;
                vec3 sun = vec3(0.76, 0.86, 0.38);
                c = mix(root, leaf, smoothstep(0.0, 0.42, height));
                c = mix(c, sun, smoothstep(0.42, 1.0, height) * (0.50 + tuft * 0.34));
                c *= (1.0 - 0.075 * side) * (0.90 + front * 0.15);
                if (bloom)
                    c = (flower & 16u) == 0u ? vec3(1.0, 0.73, 0.38) : vec3(1.0, 0.98, 0.83);
                c *= ArenaRow(0);
            } else {
                vec3 ground = ArenaRow(int(floor(fragTexCoord.y)) + 32);
                // Dark where the blades stand together, the ground's color up
                // the blade and lighter towards its tip, as far as the ground is
                // lit. One half of a blade is lighter than the other, and blades
                // and tufts each differ a little, some yellower, some bluer.
                float lightness = min(ArenaLuma(ground) * 2.5, 1.0);
                // Richer rather than paler than the ground: a bright ground's
                // color only washes out when it is made lighter.
                vec3 rich = max(mix(vec3(ArenaLuma(ground)), ground, 1.30), vec3(0.0));
                vec3 tip = mix(rich * 1.20 + 0.02 * lightness, arena[6].rgb * lightness, arena[6].w);
                c = mix(rich * 0.45, rich * 0.95, smoothstep(0.0, 0.45, height));
                c = mix(c, tip, smoothstep(0.30, 1.0, height));
                c *= mix(vec3(1.07, 1.0, 0.84), vec3(0.93, 1.0, 1.05), tone * 0.6 + tuft * 0.4);
                c *= (1.0 - 0.13 * clamp(side, -1.0, 1.0)) * (0.80 + 0.28 * front);
                // Bent blades catch more light.
                c *= 1.0 + 0.30 * sway * height;
            }
            if (clouds)
                c *= 1.0 - 0.20 * ArenaCloud(world.xz * 0.045 + wind * time * 0.035, arena[2].y);
        }
        // The panorama, floor and cutouts have no model palette. Apply the move's
        // fade directly so the old sky and ground never bleed through.
        if (scene != 0 && arenaScenery.y > 0.0 && fieldEffectMode != 32
            && (fieldEffectMode != 33 || arenaCard)) {
            int target = int(arenaScenery.z);
            vec3 fade = vec3(target & 31, (target >> 5) & 31, (target >> 10) & 31) / 31.0;
            c = mix(c, fade, arenaScenery.y);
        }
        shadedColor = vec4(c * tint, alpha * fragInColor.a);
    }
    // A sprite's image in the arena's ground: the sprite's polygons, turned
    // over about the line on the screen where it stands (the effect's phase,
    // -1 to 1 up the screen), shown at the point of the ground each pixel
    // looks at. How far that point is from the ground under the line, towards
    // the camera, tells how high up the sprite the pixel's part of the image
    // is: the image fades with it.
    if (fieldEffectMode == 35) {
        vec2 ndc = (gl_FragCoord.xy - depthViewport.xy) * 2.0 / depthViewport.zw - 1.0;
        vec3 ray = worldFromClip * vec3(ndc, 1.0);
        vec3 footRay = worldFromClip * vec3(ndc.x, fieldEffectPhase, 1.0);
        if (fieldWorld != 1 || useTexture != 1 || arena[7].x <= 0.0 || ray.y > -0.00001
            || footRay.y > -0.00001 || ndc.y > fieldEffectPhase)
            discard;
        float groundW = -worldFromClipOffset.y / ray.y;
        vec2 ground = (ray * groundW + worldFromClipOffset).xz;
        vec2 foot = (footRay * (-worldFromClipOffset.y / footRay.y) + worldFromClipOffset).xz;
        float height = length(ground - foot) * cameraWorld.y / max(length(ground - cameraWorld.xz), 0.001);
        float reach = ArenaPlatformReach(ground);
        bool onPlatform = reach < 1.0;
        if (onPlatform && arena[7].w < 0.5)
            discard;
        // The ground's depth here, a little nearer; a mirroring platform
        // lies on the ground, so its image is nearer by more.
        float nearerW = groundW * (onPlatform ? 0.95 : 0.998);
        gl_FragDepth = clamp(useWBuffer == 1 ? nearerW * (4096.0 / 16777215.0)
            : (arenaDepth.x + arenaDepth.y / nearerW) * 0.5 + 0.5, 0.0, 1.0);
        float ripple = arena[7].z;
        vec2 uv = fragTexCoord;
        float opacity = arena[7].x;
        if (ripple > 0.0) {
            float tick = floor(arena[0].x * 8.0) / 8.0;
            float wave = ArenaSwell(ground, tick) * 2.0 - 1.0;
            float perPixel = max(length(dFdx(ground)), 0.00001);
            uv += dFdx(fragTexCoord) * (wave * 0.07 * ripple / perPixel);
            // Keep the old average opacity without dimming entire rows.
            opacity *= 0.66;
        }
        vec4 image = texture(myTexture, uv);
        float alpha = image.a * fragInColor.a * opacity * (1.0 - smoothstep(0.0, max(arena[7].y, 0.01), height));
        // None far out, where the ground fades into its horizon
        alpha *= 1.0 - smoothstep(0.40, 0.92, length(ground) / max(arena[1].w, 1.0));
        if (alpha < 0.02)
            discard;
        vec3 c = polygonMode == 0 ? image.rgb * fragInColor.rgb : image.rgb;
        shadedColor = vec4(c * (ripple > 0.0 ? vec3(0.86, 0.93, 1.0) : vec3(0.94)), min(alpha, 0.97));
    }
    // The shadows of what stands in the arena, on its ground, platforms and
    // grass, and on what else is drawn as it is (34).
    if (fieldEffectMode >= 30 && fieldEffectMode <= 34 && arenaShadowCount > 0 && hasWorld)
        shadedColor.rgb *= ArenaShadowLight(world.xz);
    if (fieldEffectMode == 8) shadedColor.a *= fieldEffectPhase;
    // A character's cast shadow: its sprite drawn flat on the ground as a
    // dark silhouette of the given opacity. The outline softens with distance
    // from the feet (the sprite's bottom), like a penumbra: the sprite's
    // alpha is averaged over two rings of texels around each point.
    if (fieldEffectMode == 23) {
        float coverage = texel.a;
        if (useTexture == 1) {
            vec2 texelSize = 1.0 / vec2(textureSize(myTexture, 0));
            float spread = mix(0.6, 2.6, clamp(1.0 - fragTexCoord.y, 0.0, 1.0));
            coverage = texel.a;
            for (int i = 0; i < 8; i++) {
                float angle = float(i) * 0.785398 + 0.39;
                vec2 direction = vec2(cos(angle), sin(angle)) * texelSize * spread;
                coverage += texture(myTexture, clamp(fragTexCoord + direction, vec2(0.0), vec2(1.0))).a;
                coverage += texture(myTexture, clamp(fragTexCoord + direction * 0.5, vec2(0.0), vec2(1.0))).a;
            }
            coverage /= 17.0;
        }
        if (coverage <= 0.0)
            discard;
        float alpha = fieldEffectPhase * coverage;
        // Over the character's own contact shadow the darker of the two shows,
        // rather than both stacking into a dark blot with the contact
        // shadow's outline inside the cast shadow. The contact shadow lies on
        // its own, lower plane: follow the view ray to the point of it seen
        // here, so the two meet without a lighter seam. Falloff as mode 1.
        if (hasWorld && fieldContactShadow[0].w > 0.0) {
            vec3 center = fieldContactShadow[0].xyz;
            vec2 slope = fieldContactShadow[1].zw;
            vec3 ray = world - cameraWorld;
            float rise = ray.y - dot(slope, ray.xz);
            float t = abs(rise) > 0.0001
                ? (center.y + dot(slope, cameraWorld.xz - center.xz) - cameraWorld.y) / rise : 1.0;
            vec2 seen = cameraWorld.xz + ray.xz * t;
            float radius = length((seen - center.xz) / fieldContactShadow[1].xy);
            float contact = (1.0 - smoothstep(0.42, 1.0, radius)) * fieldContactShadow[0].w;
            // A smooth maximum: a hard one bends sharply where the contact
            // shadow's falloff meets the flat cast shadow, which reads as a
            // light line. The rounding scales with the cast shadow, so faint
            // edges and dusk shadows gain no halo.
            float knee = alpha;
            float h = max(knee - abs(contact - alpha), 0.0) / max(knee, 0.0001);
            float darkest = max(contact, alpha) + h * h * knee * 0.25;
            alpha = (darkest - contact) / max(1.0 - contact, 0.01);
        }
        shadedColor = vec4(0.10, 0.13, 0.16, alpha);
    }
    if (fieldEffectMode == 22 && useTexture == 1) {
        // Tree atlases paint the tree's shadow as a disc around the stump in
        // 32x32 stump cells. A cell is one when its center is stump with disc
        // to the left and right; disc texels inside the disc's ellipse fade
        // with the shadow, showing the ground underneath. Canopy cells and
        // canopy edges reaching into a stump cell stay opaque.
        ivec2 size = textureSize(myTexture, 0);
        ivec2 t = ivec2(floor(fragTexCoord * vec2(size))) & (size - 1);
        ivec2 cell = t & ~31;
        vec4 stump = texelFetch(myTexture, cell + ivec2(16, 12), 0);
        if (cell.x + 32 <= size.x && cell.y + 32 <= size.y && stump.a > 0.0 && stump.r >= max(stump.g, stump.b)
            && StumpDisc(texelFetch(myTexture, cell + ivec2(3, 16), 0))
            && StumpDisc(texelFetch(myTexture, cell + ivec2(28, 16), 0))) {
            vec2 d = (vec2(t - cell) + 0.5 - 16.5) / vec2(15.0, 13.0);
            if (dot(d, d) < 1.0 && StumpDisc(texel))
                shadedColor.a *= fieldEffectPhase;
        }
    }
    if (fieldEffectMode == 21 && useTexture == 1) {
        // Tree shadows painted into an opaque ground tile as a darker disc.
        // Uniform corners hold the lit ground and a uniform, darker center
        // marks the disc; textures without one (plain grass) stay as they are.
        // Shadow texels lift towards the lit ground as the shadow fades.
        ivec2 size = textureSize(myTexture, 0);
        ivec2 c = size / 2;
        vec3 corners[4] = vec3[4](texelFetch(myTexture, ivec2(1, 1), 0).rgb, texelFetch(myTexture, ivec2(size.x - 2, 1), 0).rgb,
            texelFetch(myTexture, ivec2(1, size.y - 2), 0).rgb, texelFetch(myTexture, size - 2, 0).rgb);
        vec3 cores[4] = vec3[4](texelFetch(myTexture, c - 1, 0).rgb, texelFetch(myTexture, ivec2(c.x, c.y - 1), 0).rgb,
            texelFetch(myTexture, ivec2(c.x - 1, c.y), 0).rgb, texelFetch(myTexture, c, 0).rgb);
        vec3 lit = (corners[0] + corners[1] + corners[2] + corners[3]) * 0.25;
        vec3 core = (cores[0] + cores[1] + cores[2] + cores[3]) * 0.25;
        const vec3 luma = vec3(0.25, 0.5, 0.25);
        float spread = 0.0;
        for (int i = 0; i < 4; i++)
            spread = max(spread, max(abs(dot(corners[i] - lit, luma)), abs(dot(cores[i] - core, luma))));
        if (dot(lit - core, luma) > 0.04 && spread < 0.02) {
            float shade = smoothstep(0.005, 0.03, dot(lit - texel.rgb, luma));
            vec3 ground = mix(texel.rgb, lit, shade * (1.0 - clamp(fieldEffectPhase, 0.0, 1.0)));
            shadedColor.rgb = polygonMode == 0 ? ground * fragInColor.rgb : ground;
        }
    }
    if (fieldEffectMode == 9) {
        // Glass/light materials retain texture detail, but emission bypasses
        // daylight tint. No heuristic selects dark pixels from other textures.
        float detail = useTexture == 1 ? dot(texel.rgb, vec3(0.25,0.5,0.25)) : dot(shadedColor.rgb,vec3(0.25,0.5,0.25));
        vec3 warm = vec3(1.0,0.78,0.38) * sqrt(max(0.0,detail));
        shadedColor.rgb = mix(Grade(shadedColor.rgb), warm, clamp(fieldEffectPhase,0.0,1.0));
        emitted = warm * clamp(fieldEffectPhase,0.0,1.0);
    }
    if (fieldEffectMode == 10) {
        vec3 source = useTexture == 1 ? texel.rgb : shadedColor.rgb;
        shadedColor.rgb = mix(Grade(shadedColor.rgb), source, clamp(fieldEffectPhase,0.0,1.0));
        emitted = source * clamp(fieldEffectPhase,0.0,1.0);
    }
    if (fieldEffectMode == 13 || fieldEffectMode == 18) {
        // Lamp meshes share one texture between post and glass. Only the
        // near-white glass emits; the post keeps ordinary lighting. 18 keeps
        // only the very brightest texels, for light bars inside white trim.
        vec3 source = useTexture == 1 ? texel.rgb : shadedColor.rgb;
        float luma = dot(source, vec3(0.25,0.5,0.25));
        float glass = fieldEffectMode == 13 ? smoothstep(0.70, 0.90, luma) : smoothstep(0.90, 0.97, luma);
        float lit = clamp(fieldEffectPhase,0.0,1.0) * glass;
        shadedColor.rgb = mix(Grade(shadedColor.rgb), source, lit);
        emitted = source * lit;
    }
    if (fieldEffectMode == 14 || fieldEffectMode == 16) {
        // Buildings whose lights share a texture with plain walls: only
        // strongly colored texels light up. 14 keeps their own color (neon
        // bulbs), 16 turns them into warm lit windows.
        // Neon is keyed from the texture: warm dusk lighting can make the
        // Game Corner's beige roof as saturated as its bulbs. Window panes
        // also use material colors to tint otherwise gray textures.
        vec3 source = useTexture == 1 ? texel.rgb : shadedColor.rgb;
        vec3 keyColor = fieldEffectMode == 14 ? source : shadedColor.rgb;
        float keyPeak = max(keyColor.r, max(keyColor.g, keyColor.b));
        float saturation = (keyPeak - min(keyColor.r, min(keyColor.g, keyColor.b))) / max(keyPeak, 0.001);
        float peak = max(shadedColor.r, max(shadedColor.g, shadedColor.b));
        float key = fieldEffectMode == 14 ? smoothstep(0.40, 0.60, saturation) : smoothstep(0.08, 0.16, saturation);
        float lit = clamp(fieldEffectPhase,0.0,1.0) * key;
        float brightness = useTexture == 1 ? max(source.r, max(source.g, source.b)) : 1.0;
        vec3 glow = fieldEffectMode == 14 ? shadedColor.rgb / max(peak, 0.001) * brightness
            : vec3(1.0,0.78,0.38) * sqrt(brightness);
        shadedColor.rgb = mix(Grade(shadedColor.rgb), glow, lit);
        emitted = glow * lit;
    }
    if (fieldEffectMode == 20) {
        // An emblem sharing its texture with stone and roof: only yellow
        // (not orange) texels emit, at full brightness in their own hue.
        vec3 source = useTexture == 1 ? texel.rgb : shadedColor.rgb;
        float peak = max(source.r, max(source.g, source.b));
        float yellow = (min(source.r, source.g) - source.b) / max(peak, 0.001);
        float key = smoothstep(0.25, 0.40, yellow) * smoothstep(0.65, 0.80, source.g / max(source.r, 0.001));
        vec3 glow = min(source / max(peak, 0.001), vec3(1.0));
        float lit = clamp(fieldEffectPhase,0.0,1.0) * key;
        shadedColor.rgb = mix(Grade(shadedColor.rgb), glow, lit);
        emitted = glow * lit;
    }
    // Ground pools and emissive materials apply the grade themselves.
    bool selfTinted = fieldEffectMode == 7 || (fieldEffectMode >= 9 && fieldEffectMode <= 10)
        || fieldEffectMode == 13 || fieldEffectMode == 18 || fieldEffectMode == 20 || fieldEffectMode == 14 || fieldEffectMode == 16 || fieldEffectMode == 17 || fieldEffectMode == 24 || fieldEffectMode == 36 || fieldEffectMode == 42;
    // Alpha textures contain both opaque and translucent pixels. Only opaque
    // pixels write depth by default, even when they share the same polygon.
    if(shadedColor.a <= 0.0 ||
       (alphaPass == 1 && shadedColor.a < 1.0) ||
       (alphaPass >= 2 && shadedColor.a >= 1.0)) {
        discard;
    }
    
    // Fog is applied after translucent polygons have been blended. A flashlight
    // disables fog for covered pixels, revealing the already rendered world.
    // Lights mirrored in a water surface (mode 27; libntr places each
    // reflection on the water in front of its light). Ripples break the
    // mirror image into a column of dashes reaching down the screen, on the
    // DS pixel grid like the art: each two-pixel row shifts sideways and
    // changes length a few times a second, and the light catches mostly on
    // the crests of the water's own painted waves. The column tapers and
    // fades away from the light, its start glows nearly white, and a faint
    // haze of the light's color surrounds it.
    if (fieldEffectMode == 27 && emitterCount > 0 && hasWorld) {
        vec2 p = floor(world.xz) + 0.5;
        float tick = floor(fieldTime * 6.0);
        vec3 waterTexel = useTexture == 1 ? texel.rgb : shadedColor.rgb;
        float crest = 0.55 + 0.45 * smoothstep(0.50, 0.62, dot(waterTexel, vec3(0.25, 0.5, 0.25)));
        for (int i = 0; i < emitterCount; i++) {
            vec2 spot = emitterPosition[i].xy;
            float h = emitterPosition[i].z;
            vec2 down = reflectionDown;
            vec2 d = p - spot;
            float along = dot(d, down);
            float len = min(22.0 + h * 1.0, 54.0), width = min(5.0 + h * 0.1, 8.0);
            if (along < -6.0 || along > len) continue;
            float u = clamp(along / len, 0.0, 1.0);
            float row = floor(along / 2.0);
            // Upload slots follow camera distance and can change on stairs.
            // Anchor the pattern to the light instead; rounding also absorbs
            // small errors from reconstructing its world position from clip.
            uint lightSeed = HashCell(ivec2(floor(spot + 0.5)));
            uint rh = HashCell(ivec2(int(row), int(tick)) + ivec2(int(lightSeed & 65535u), int(lightSeed >> 16)));
            float shift = (float(rh & 15u) / 15.0 - 0.5) * 3.0 * (0.5 + u);
            float dash = width * (0.8 + 0.5 * float((rh >> 4) & 7u) / 7.0) * mix(1.0, 0.55, u);
            float across = abs(dot(d, vec2(-down.y, down.x)) + shift);
            float core = (1.0 - step(dash * 0.5, across)) * crest;
            // Some rows drop out entirely further from the light.
            core *= ((rh >> 8) & 7u) < uint(u * 4.0) ? 0.0 : 1.0;
            float fade = along >= 0.0 ? 1.0 - u * u : 1.0 - smoothstep(0.0, 6.0, -along);
            float haze = exp(-across * across / (width * width * 1.8)) * 0.22;
            float amount = emitterPosition[i].w * fade * max(core, haze);
            vec3 hue = mix(emitterColor[i], vec3(1.0), 0.3 * core * (1.0 - smoothstep(0.0, 0.25, u)));
            waterGlow += hue * amount;
            waterLight += amount;
        }
    }
#ifdef SIM_PACK_MATERIAL
    if (scenery) {
        shadedColor.rgb = packMaterial(shadedColor.rgb, fragTexCoord, texel.rgb, fragInColor.rgb,
                                       world, surfaceNormal, fieldEffectMode);
    }
#endif
    // Rain on world surfaces. The world position's screen-space derivatives
    // give the surface normal. Everything darkens and gets richer, and drops
    // burst on it. Up-facing paths and sand (mode 26) collect puddles.
    float puddle = 0.0, puddleLevel = 0.0, rainGlint = 0.0, sheen = 0.0;
    vec2 rainPixel = floor(world.xz) + 0.5;
    if (fieldSurface == 1 && fieldWetness > 0.0 && hasWorld
        && (fieldEffectMode == 0 || fieldEffectMode == 8 || fieldEffectMode == 21 || fieldEffectMode == 22 || fieldEffectMode == 26
            || fieldEffectMode == 27 || fieldEffectMode == 38 || fieldEffectMode == 39)) {
        vec3 n = normalize(cross(dFdx(world), dFdy(world)));
        if (dot(n, cameraWorld - world) < 0.0) n = -n;
        float wet = clamp(fieldWetness, 0.0, 1.0);
        vec3 c = shadedColor.rgb;
        float luma = dot(c, vec3(0.25, 0.5, 0.25));
        float up = smoothstep(0.80, 0.95, n.y);
        c = mix(c, max(mix(vec3(luma), c, 1.30) * mix(0.86, 0.80, up), vec3(0.0)), wet);
        // Gusts sweep across the ground as bands of heavier rain.
        float gust = smoothstep(0.30, 0.75, ValueNoise(rainPixel - rainDrift, 74.0));
        if (rain.w > 0.0) {
            float density = mix(0.16 + 0.22 * gust, 0.34 + 0.56 * gust, rain.y) * wet;
            // Slopes, leaves and walls are seen edge-on; use the screen's rows.
            vec2 spot = up > 0.5 ? world.xz : vec2(world.x, world.z * 0.86 - world.y * 0.5);
            rainGlint = RainImpacts(spot, up > 0.5 ? density : density * 0.55) * mix(0.17, 0.30, up);
        }
        if (fieldEffectMode == 38 && rain.x > 0.0) {
            // A pond painted into the ground: its water is the blue part.
            vec3 art = useTexture == 1 ? texel.rgb : vec3(0.0);
            puddle = smoothstep(1.15, 1.35, art.b / max(art.r, 0.01)) * wet;
            puddleLevel = 1.0;
        }
        // Open water takes the color of the clouds.
        float open = fieldEffectMode == 27 ? 1.0 : 0.0;
        if (fieldEffectMode == 39 && useTexture == 1) open = smoothstep(1.15, 1.45, texel.b / max(texel.r, 0.01));
        if (open > 0.0)
            c = mix(c, vec3(luma) * mix(vec3(0.80, 1.00, 1.22), vec3(0.78, 0.92, 1.06), rain.y), (0.28 + 0.22 * rain.y) * wet * open);
        if (fieldEffectMode == 26 && up > 0.0 && rain.x > 0.0) {
            float level = texture(puddleDepth, rainPixel / vec2(1536.0, 1024.0)).r + rain.x - 1.0;
            puddleLevel = level;
            puddle = up * step(0.0, level) * wet;
            // The ground is soaked around a puddle and darkest at its edge.
            c *= 1.0 - 0.26 * smoothstep(-0.16, 0.0, level) * wet;
            sheen = up * wet;
        }
        shadedColor.rgb = c;
    }
    // A character near a warm light source at night: its own colors, lit
    // warm, take over from the night grade as far as the light reaches.
    vec3 warmLit = shadedColor.rgb * vec3(1.05, 0.86, 0.62);
    if (!selfTinted) shadedColor.rgb = Grade(shadedColor.rgb);
    // Wet ground and puddles show light that is already graded.
    if (puddle > 0.0) {
        vec3 ripple = RainRipples(rainPixel, mix(0.42, 0.85, rain.y));
        // The wind ruffles the surface a little between the drops.
        vec2 shift = ripple.xy + vec2(sin(rainPixel.y * 0.9 + fieldTime * 2.6) * 0.45, 0.0);
        // Clouds pass over, seen at the depth of the sky.
        float cloud = ValueNoise(rainPixel * vec2(1.0, 1.5) + ripple.xy * 5.0 + vec2(5.0, -3.0) * fieldTime, 38.0);
        // Water has a color of its own, or it looks like metal; storms gray it.
        vec3 tint = mix(vec3(0.67, 0.90, 1.02), vec3(0.80, 0.94, 1.04), rain.y);
        vec3 sky = rainSky * tint * (0.74 + 0.40 * cloud);
        vec4 mirror = PuddleMirror(vec3(rainPixel.x, world.y, rainPixel.y), shift);
        vec3 image = mix(sky, mirror.rgb * mix(tint, vec3(1.0), 0.35) * 0.80 + sky * 0.20, mirror.a * 0.80);
        // The ground shows through, most of all in the shallows at the edge.
        float cover = mix(0.34, mix(0.68, 0.78, rain.y), smoothstep(0.0, 0.14, puddleLevel));
        vec3 water = mix(shadedColor.rgb * tint * 0.78, image, cover);
        water += rainSky * (max(ripple.z, 0.0) * 0.55 - max(-ripple.z, 0.0) * 0.28);
        shadedColor.rgb = mix(shadedColor.rgb, water, puddle);
    } else if (sheen > 0.0) {
        shadedColor.rgb = mix(shadedColor.rgb, rainSky, 0.09 * sheen);
    }
    shadedColor.rgb += (rainSky * 0.7 + 0.3 * dot(rainSky, vec3(0.33))) * rainGlint;
    // Under a canopy. Following the light down to the forest floor puts trees,
    // characters and the ground beneath them in the same beam. Shadows and
    // other overlays only darken or tint what is already lit.
    if (canopyLight.a > 0.0 && hasWorld && !selfTinted && (fieldEffectMode == 0 || fieldEffectMode > 7) && fieldEffectMode != 23) {
        float light = CanopyLight(world.xz + world.y * canopySlant, canopyLevel);
        vec3 shade = shadedColor.rgb * canopyShade;
        // Mostly adds the light's own color, or grass turns neon instead of
        // sunny. Outlines stay dark and pale colors keep their detail.
        vec3 base = clamp(shadedColor.rgb, 0.0, 1.0);
        vec3 lit = base + (1.0 - base) * (0.35 * base + 0.26 * smoothstep(0.0, 0.3, dot(base, vec3(0.25, 0.5, 0.25)))) * canopyLight.rgb * canopyLight.rgb;
        shadedColor.rgb = mix(shadedColor.rgb, mix(shade, lit, light), canopyLight.a);
    }
    // Mirrored light takes over the water's color in its own hue, like the
    // glow it comes from, and brightens it a little.
    if (waterLight > 0.0) {
        vec3 hue = waterGlow / waterLight;
        float cover = clamp(waterLight * 1.6, 0.0, 0.9);
        shadedColor.rgb = min(mix(shadedColor.rgb, hue, cover) + hue * cover * 0.25, vec3(1.0));
    }
    if (fieldEffectMode == 25) shadedColor.rgb = mix(shadedColor.rgb, min(warmLit, vec3(1.0)), clamp(fieldEffectPhase, 0.0, 1.0));
    // Drifting mist low over the ground, on the DS pixel grid. It covers
    // surfaces and sprites in its own graded color and thins overlays such
    // as shadows and water shimmer rather than brightening them.
    if (hasWorld && groundMist.a > 0.0) {
        vec2 p = floor(world.xz) + 0.5;
        // Pixels above the layer skip the drifting noise.
        float low = 1.0 - smoothstep(0.0, groundMistLayer.y, world.y - groundMistLayer.x);
        float mist = 0.0;
        if (low > 0.0) {
            float wisps = ValueNoise(p + vec2(7.0, 2.0) * fieldTime, 90.0) * 0.6 + ValueNoise(p + vec2(-4.0, 5.0) * fieldTime, 31.0) * 0.4;
            mist = clamp(groundMist.a * low * smoothstep(0.25, 0.75, wisps), 0.0, 1.0);
        }
        bool overlay = (fieldEffectMode >= 1 && fieldEffectMode <= 7) || fieldEffectMode == 17 || fieldEffectMode == 23 || fieldEffectMode == 24 || fieldEffectMode == 36 || fieldEffectMode == 37
            || (fieldEffectMode >= 40 && fieldEffectMode <= 42);
        if (overlay) shadedColor.a *= 1.0 - mist;
        else shadedColor.rgb = mix(shadedColor.rgb, Grade(groundMist.rgb), mist);
    }
    // Perspective clip W gives distance along the camera's view axis. Keep
    // near objects clear, and never replace the game's authored fog state.
    if (useFog == 0 && atmosphereFog.a > 0.0) {
        float viewDistance = 1.0 / max(reciprocalW, 0.000001);
        float haze = smoothstep(atmosphereRange.x, atmosphereRange.y, viewDistance) * atmosphereFog.a;
        shadedColor.rgb = mix(shadedColor.rgb, Grade(atmosphereFog.rgb), haze);
    }
    // Debug view of the emission buffer, plus the ground pools.
    if (fieldEmissionOnly != 0 && fieldEffectMode != 7) shadedColor.rgb = emitted;
    color = shadedColor;
    // Source-atop uses premultiplied RGB and preserves the surface alpha.
    if (alphaPass == 3) color.rgb *= color.a;
    // Ground pools and other translucent glows neither emit nor occlude light.
    emission = vec4(emitted * fieldEmissionWeight, fieldEffectMode == 7 ? 0.0 : shadedColor.a);
    // Without fog the color is free to tell sprites apart; see sceneSprites.
    fogData = vec4(rain.w > 0.0 && fieldSurface == 0 ? 1.0 : 0.0, 0.0, 0.0, 0.0);
    if(useFog == 1) {
        float fogFactor = 0.0;
        if(fogDepth < fogDepthBoundary[0]) {
            
            fogFactor = fogDensity[0];
        } else {
            int foundIdx = 31;
            for(int i=1; i<32; i++) {
                if(fogDepth < fogDepthBoundary[i]) {
                    foundIdx = i;
                    break;
                }
            }
            if(foundIdx == 31) {
                fogFactor = fogDensity[foundIdx];
            } else {
                float interpolationFactor = (fogDepthBoundary[foundIdx-1] - fogDepth) / (fogDepthBoundary[foundIdx] - fogDepthBoundary[foundIdx-1]);
                fogFactor = (fogDensity[foundIdx - 1] * (interpolationFactor)) + (fogDensity[foundIdx] * (1.0-interpolationFactor));
            }
        }
        fogData = vec4(fogColor.rgb, fogFactor);
    }
    // DS green uses five bits. Carry the scenery tag in the spare bits of
    // the same sample, through MSAA, coverage repair and arena scaling.
    if (packWorld) fogData.g = (round(fogData.g * 31.0) * 8.0 + (scenery ? 6.0 : 0.0)) / 255.0;
}
)""

