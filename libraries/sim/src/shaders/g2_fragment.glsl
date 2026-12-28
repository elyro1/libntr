R""(
#version 420 core

uniform sampler2D myTexture;
uniform sampler2D g3FogTexture;
// Blurred 3D emission; strength is zero unless the field opts in this frame.
uniform sampler2D bloomTexture;
uniform float bloomStrength;
uniform float g3FogAlpha;
uniform bool g3FogAlphaOnly;
uniform sampler2D bgTexture[4];
uniform sampler2D objTexture[5]; //The extra element is for OBJs drawn on top of all BGs
uniform sampler2D objWindowTexture;
uniform int objPriorities;
uniform usampler2D windowMaskTexture;
uniform usampler2D scanlineBlendTexture;
int bldcnt;
int bldalpha;
int bldy;
int windowMask;
uniform int topScreen;
uniform int dispcnt;
uniform vec4 backdropColor;
uniform int bg0as3d;

smooth in vec2 fragTexCoord;
//uniform float inAlpha;
uniform float inMasterBrightFactor;
uniform int inMasterBrightMode;
// SIM_SetMasterBrightnessFirstLine: scanlines above it keep full brightness.
uniform int masterBrightFirstLine;
// SIM_HoldMainScreen: the held frame (drawable pixels), mixed in from heldScreenFirstLine down.
uniform sampler2D heldScreenTexture;
uniform float heldScreenWeight;
uniform int heldScreenFirstLine;
out vec4 color;
uniform float presentationWidth;
uniform float borderWidth;
uniform float fieldWidth;
uniform bool fieldOverlayTiled;
uniform int fieldTransitionMask;
// SIM_SetFieldEdgeRows: a main-engine BG layer whose edge dots carry on into the wide view's sides on rows
// [edgeRows.x, edgeRows.y), or -1
uniform int edgeLayer;
uniform vec2 edgeRows;
uniform bool fieldDarknessMask;
uniform bool fieldMoveCutIn;
uniform bool wideTrainerBanner;
uniform bool screenFadeWindows;
uniform vec4 fieldMoveWindow;
uniform sampler2DArray fieldParticlesTexture;
uniform bool fieldParticlesEnabled;
// SIM_SetWideUI: OBJs come from fieldParticlesTexture everywhere, and the BG
// layers in wideBgMask are 512 dots wide, the native screen in their first half.
uniform bool wideUI;
uniform int wideBgMask;
uniform int menuBackgroundLayers;
uniform int menuBackgroundMode;
// Matches SIMMenuBackgroundMode in sim.h.
const int menuBackgroundExtendTopRight = 1;
const int menuBackgroundExtendLeftEdge = 2;
const int menuBackgroundPadBorders = 3;
const int menuBackgroundRepeatBottomRightStrip = 4;
uniform bool singleScreen;
uniform sampler2D sideAverageTexture;
uniform bool sideAverageValid;
uniform bool averagePass;
// SIM_SetWideUISmoothBg: this BG (-1: none) shows a ramp position field
// stretched over the view, colored from the live ramp palette entries.
uniform int smoothBgLayer;
uniform sampler2D smoothBgTexture;
uniform vec3 smoothBgRamp[32];
uniform int smoothBgRampSize;
// SIM_SetVignette: center x, y and inner, outer radii in native dots; the
// layers (bits 0-3 BGs, 4 OBJ) it leaves alone.
uniform vec4 vignette;
uniform float vignetteStrength;
uniform int vignetteKeepLayers;
vec2 uiCoord;
vec2 worldCoord;

bool insideFieldMoveWindow() {
    // Scale only the horizontal reveal. The band keeps its native height.
    float x = fragTexCoord.x * 256.0;
    float y = ((topScreen == 1 ? 1.0 : 0.5) - uiCoord.y) * 384.0;
    // The DS exclusive right edge is 255; cover the final widescreen column.
    float right = fieldMoveWindow.z == 255.0 ? 256.0 : fieldMoveWindow.z;
    return (dispcnt & (1 << 13)) != 0 && x >= fieldMoveWindow.x && x < right
        && y >= fieldMoveWindow.y && y < fieldMoveWindow.w;
}

float menuBackgroundX(out float coverageX) {
    coverageX = -1.0;
    float x = uiCoord.x * 256.0;
    if (menuBackgroundMode == menuBackgroundPadBorders && presentationWidth > 256.0) {
        const float leftBorder = 16.0;
        const float rightBorder = 8.0;
        const float paperRight = 256.0 - rightBorder;
        const float strip = 8.0;
        float viewX = fragTexCoord.x * presentationWidth;
        float fromRight = presentationWidth - viewX;
        if (viewX < leftBorder) return viewX / 256.0;
        if (fromRight < rightBorder) return (256.0 - fromRight) / 256.0;
        // Repeat the paper near each border, leaving the center at native scale.
        if (x < leftBorder) x = leftBorder + mod(x - leftBorder, strip);
        if (x >= paperRight) {
            // Use plain ruled paper from the left for the right margin. Read
            // coverage from the right so a turning page reveals the one below.
            float phase = mod(x - paperRight, strip);
            coverageX = (paperRight - strip + phase) / 256.0;
            x = leftBorder + phase;
        }
    }

    if (menuBackgroundMode == menuBackgroundExtendLeftEdge && x >= 256.0) {
        x = 0.5;
    }
    return clamp(x, 0.5, 255.5) / 256.0;
}

vec4 sampleSmoothBg() {
    float line = ((topScreen == 1 ? 1.0 : 0.5) - fragTexCoord.y) * 384.0;
    float t = texture(smoothBgTexture, vec2(fragTexCoord.x, line / 192.0)).r * float(smoothBgRampSize - 1);
    int i = clamp(int(floor(t)), 0, smoothBgRampSize - 2);
    vec3 c = mix(smoothBgRamp[i], smoothBgRamp[i + 1], clamp(t - float(i), 0.0, 1.0));
    // Half an 8-bit step of noise keeps the gradient from banding.
    float noise = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
    return vec4(clamp(c + (noise - 0.5) / 255.0, 0.0, 1.0), 1.0);
}

vec4 sampleScene(vec2 sceneCoord, out bool scenery) {
    vec4 scene = texture(bgTexture[0], sceneCoord);
    // Rendering into transparent black stores premultiplied RGB.
    if (scene.a > 0.0) scene.rgb /= scene.a;
    vec4 fog = texture(g3FogTexture, sceneCoord);
    scenery = false;
#ifdef SIM_PACK_WORLD
    // Undo the tag in g3_fragment, restoring the original RGBA8 green.
    float green = round(fog.g * 255.0);
    scenery = mod(green, 8.0) >= 3.0;
    fog.g = round(floor(green / 8.0) * (255.0 / 31.0)) / 255.0;
#endif
    if (!g3FogAlphaOnly) scene.rgb = mix(scene.rgb, fog.rgb, fog.a);
    scene.a = mix(scene.a, g3FogAlpha, fog.a);
    if (bloomStrength > 0.0) {
        // Screen blending keeps bright sources from clipping to white.
        vec2 bloomCoord = vec2(sceneCoord.x, (sceneCoord.y + float(topScreen)) * 0.5);
        vec3 glow = min(texture(bloomTexture, bloomCoord).rgb * bloomStrength, vec3(1.0));
        scene.rgb = 1.0 - (1.0 - clamp(scene.rgb, 0.0, 1.0)) * (1.0 - glow);
    }
    return scene;
}

#ifdef SIM_PACK_WORLD
uniform float packTime;
vec3 packPost(vec3 rgb, vec2 uv, vec2 texel);

vec2 packExtent() {
    return vec2(fieldWidth / 448.0, 1.0);
}
vec3 packSample(vec2 uv) {
    vec2 halfPixel = 0.5 / vec2(textureSize(bgTexture[0], 0));
    vec2 edge = 0.5 * (1.0 - packExtent()) + halfPixel;
    vec2 coord = clamp(0.5 + (uv - 0.5) * packExtent(), edge, 1.0 - edge);
    bool scenery;
    return sampleScene(coord, scenery).rgb;
}
#endif

vec4 sampleBg(int layer) {
    if (wideTrainerBanner) {
        if (layer == 3) {
            if ((windowMask & (1 << layer)) == 0) return vec4(0.0);
            return texture(bgTexture[layer], vec2(fract(uiCoord.x * 0.5), uiCoord.y));
        }
        // Keep the widened field and its overlays behind the banner. When the
        // field is native-width, the sides have no world to composite.
        if (fieldWidth == 256.0 && (uiCoord.x < 0.0 || uiCoord.x >= 1.0)) return vec4(0.0);
    }
    if (fieldMoveCutIn && layer == 3) {
        if (!insideFieldMoveWindow()) return vec4(0.0);
        // Continue the moving pattern at its original pixel scale.
        return texture(bgTexture[layer], vec2(fract(uiCoord.x), uiCoord.y));
    }
    if ((windowMask & (1 << layer)) == 0) return vec4(0.0);
    if (layer == smoothBgLayer) return sampleSmoothBg();
    if (layer == fieldTransitionMask) {
        // A screen-covering wipe uses the whole viewport, independently of
        // the native UI and the wider 3D world beneath its transparent dots.
        return texture(bgTexture[layer], fragTexCoord);
    }
    if (layer == 0 && bg0as3d != 0) {
        // The 3D target contains just the main engine, whichever screen it drives.
        vec2 sceneCoord = vec2(worldCoord.x, worldCoord.y * 2.0 - float(topScreen));
        bool scenery;
        vec4 scene = sampleScene(sceneCoord, scenery);
#ifdef SIM_PACK_WORLD
        if (scenery && scene.a > 0.0) {
            vec2 uv = 0.5 + (sceneCoord - 0.5) / packExtent();
            vec2 texel = 1.0 / (vec2(textureSize(bgTexture[0], 0)) * packExtent());
            scene.rgb = packPost(scene.rgb, uv, texel);
        }
#endif
        return scene;
    }
    // Field weather/shading overlays blend BG2 over the 3D world. Repeat
    // seamless textures; extend cave mask edges without repeating the opening.
    bool fieldOverlay = fieldWidth > 256.0 && bg0as3d != 0 && layer == 2
        && (fieldDarknessMask || fieldOverlayTiled || (((bldcnt >> 6) & 3) == 1
            && (bldcnt & (1 << 2)) != 0 && (bldcnt & (1 << 8)) != 0));
    if (fieldOverlay) {
        if (fieldOverlayTiled) {
            return texture(bgTexture[layer], vec2(fract(uiCoord.x), uiCoord.y));
        }
        vec2 overlayCoord = vec2(clamp(uiCoord.x, 0.5 / 256.0, 255.5 / 256.0), uiCoord.y);
        return texture(bgTexture[layer], overlayCoord);
    }
    if (layer == edgeLayer && fieldWidth > 256.0 && (uiCoord.x < 0.0 || uiCoord.x >= 1.0)) {
        float y = ((topScreen == 1 ? 1.0 : 0.5) - uiCoord.y) * 384.0;
        if (y >= edgeRows.x && y < edgeRows.y) {
            return texture(bgTexture[layer], vec2(clamp(uiCoord.x, 0.5 / 256.0, 255.5 / 256.0), uiCoord.y));
        }
    }
    if (wideUI && ((wideBgMask >> layer) & 1) != 0) {
        return texture(bgTexture[layer], vec2(fract(uiCoord.x * 0.5), uiCoord.y));
    }
    if ((menuBackgroundLayers & (1 << layer)) != 0) {
        if (uiCoord.x < 0.0 || uiCoord.x >= 1.0) {
            if (menuBackgroundMode == menuBackgroundExtendTopRight) {
                return texelFetch(bgTexture[layer], ivec2(255, topScreen == 1 ? 383 : 191), 0);
            }
            if (menuBackgroundMode == menuBackgroundRepeatBottomRightStrip) {
                int row = int(floor(uiCoord.y * 384.0)) % 8;
                return texelFetch(bgTexture[layer], ivec2(255, (topScreen == 1 ? 192 : 0) + row), 0);
            }
        }
        float coverageX;
        float x = menuBackgroundX(coverageX);
        vec4 pixel = texture(bgTexture[layer], vec2(x, uiCoord.y));
        if (coverageX >= 0.0) {
            pixel.a = min(pixel.a, texture(bgTexture[layer], vec2(coverageX, uiCoord.y)).a);
        }
        return pixel;
    }
    if (uiCoord.x < 0.0 || uiCoord.x >= 1.0) return vec4(0.0);
    return texture(bgTexture[layer], uiCoord);
}
vec4 sampleObj(int layer) {
    if ((objPriorities & (1 << layer)) == 0) return vec4(0.0);
    if (!fieldMoveCutIn && (windowMask & 16) == 0) return vec4(0.0);
    if (wideUI) {
        if ((windowMask & 16) == 0 || layer > 3) return vec4(0.0);
        return texture(fieldParticlesTexture, vec3(worldCoord, float(layer)));
    }
    if (uiCoord.x < 0.0 || uiCoord.x >= 1.0) {
        if (fieldParticlesEnabled && fieldWidth > 256.0 && bg0as3d != 0 && layer < 4) {
            if (fieldMoveCutIn && !insideFieldMoveWindow()) return vec4(0.0);
            return texture(fieldParticlesTexture, vec3(worldCoord, float(layer)));
        }
        return vec4(0.0);
    }
    if ((windowMask & 16) == 0) return vec4(0.0);
    return texture(objTexture[layer], uiCoord);
}
vec4 sampleWindow() {
    if (uiCoord.x < 0.0 || uiCoord.x >= 1.0) return vec4(0.0);
    return texture(objWindowTexture, uiCoord);
}
vec4 sideBackground() {
    // A single reduced screen color prevents UI shapes from leaking into the sides.
    vec3 average = sideAverageValid
        ? textureLod(sideAverageTexture, vec2(0.5), 8.0).rgb
        : backdropColor.rgb;
    float x = abs(fragTexCoord.x - 0.5) * presentationWidth;
    float distance = clamp((x - 128.0) / max((borderWidth - 256.0) * 0.5, 1.0), 0.0, 1.0);
    float shade = mix(0.55, 0.20, smoothstep(0.0, 1.0, distance));
    return vec4(average * shade, 1.0);
}

void main()
{
    uiCoord = vec2(0.5 + (fragTexCoord.x - 0.5) * presentationWidth / 256.0, fragTexCoord.y);
    worldCoord = vec2(0.5 + (fragTexCoord.x - 0.5) * presentationWidth / 448.0, fragTexCoord.y);
    int oamsDrawn = 0;
    int currentBgDrawn = 5; // Backdrop
    if(topScreen == 1) {
        if(fragTexCoord.t < 0.5){
            discard;
        }
    } else {
        if(fragTexCoord.t >= 0.5){
            discard;
        }
    }
    int row = clamp(int(floor(fragTexCoord.y * 384.0)), 0, 383);
    // Fade windows describe a whole-screen reveal, independently of native UI.
    // Sample their native mask across the viewport without stretching the scene.
    float maskX = screenFadeWindows ? fragTexCoord.x : uiCoord.x;
    if (wideTrainerBanner && (maskX < 0.0 || maskX >= 1.0))
        maskX = clamp(maskX, 0.0, 254.5 / 256.0);
    int maskPixel = int(floor(maskX * 256.0 + (screenFadeWindows ? 0.0001 : 0.0)));
    // Fade assets use 255 as their full-width exclusive edge. Include the
    // outermost column when widening that edge, as the HM cut-in does.
    if (screenFadeWindows && presentationWidth > 256.0) maskPixel = min(maskPixel, 254);
    int column = clamp(maskPixel + 96, 0, 447);
    uvec2 masks = texelFetch(windowMaskTexture, ivec2(column, row), 0).rg;
    windowMask = int(masks.r);
    if ((windowMask & 128) != 0 && sampleWindow().a > 0.1)
        windowMask = int(masks.g);
    bool effectsEnabled = (windowMask & 32) != 0;
    uvec4 blend = texelFetch(scanlineBlendTexture, ivec2(0, row), 0);
    bldcnt = int(blend.r);
    bldalpha = int(blend.g);
    bldy = int(blend.b);
    bool outside = uiCoord.x < 0.0 || uiCoord.x >= 1.0;
    bool filler = singleScreen && fieldWidth == 256.0 && outside && !wideTrainerBanner && !wideUI
        && menuBackgroundLayers == 0;
    if (filler) {
        color = sideBackground();
    } else {
        // A later BG blends against the previous layer's original sample,
        // even if that layer was itself blended or brightened.
        vec3 previous = backdropColor.rgb;
        for (int i = 0; i < 4; i++) {
            int entry = int(blend.a) >> (i * 4);
            int bgNum = entry & 3;
            int curPrio = (entry >> 2) & 3;
            for (int j = 3 - oamsDrawn; j > curPrio; j--) {
                vec4 obj = sampleObj(j);
                if (obj.a > 0.1) {
                    color = obj;
                    previous = obj.rgb;
                    currentBgDrawn = 4;
                }
                oamsDrawn++;
            }

            vec4 bg = sampleBg(bgNum);
            if (bg.a <= 0.0) continue;
            bool is3D = bgNum == 0 && bg0as3d != 0;
            bool secondTarget = ((bldcnt >> (8 + currentBgDrawn)) & 1) != 0;
            int effect = effectsEnabled && (bldcnt & (1 << bgNum)) != 0 ? (bldcnt >> 6) & 3 : 0;
            // 3D alpha applies even if the window disables ordinary color effects.
            if ((is3D && secondTarget) || effect == 1) {
                if (secondTarget) {
                    float alphaA = is3D ? bg.a : min(16.0, float(bldalpha & 31)) / 16.0;
                    float alphaB = is3D ? 1.0 - alphaA : min(16.0, float((bldalpha >> 8) & 31)) / 16.0;
                    color = vec4(min(vec3(1.0), bg.rgb * alphaA + previous * alphaB), 1.0);
                } else {
                    color = bg;
                }
            } else if (effect == 2) {
                float factor = min(16.0, float(bldy & 31)) / 16.0;
                color = vec4(bg.rgb + (1.0 - bg.rgb) * factor, 1.0);
            } else if (effect == 3) {
                float factor = min(16.0, float(bldy & 31)) / 16.0;
                color = vec4(max(vec3(0.0), bg.rgb - bg.rgb * factor), 1.0);
            } else {
                color = vec4(bg.rgb, 1.0);
            }
            previous = bg.rgb;
            currentBgDrawn = bgNum;
        }
        for (int i = 3 - oamsDrawn; i >= 0; i--) {
            vec4 obj = sampleObj(i);
            if (obj.a > 0.1) {
                color = obj;
                currentBgDrawn = 4;
            }
        }
        if (currentBgDrawn == 5) {
            color = wideTrainerBanner && fieldWidth == 256.0 && outside ? vec4(0.0, 0.0, 0.0, 1.0) : backdropColor;
        }
    } // End scene composition; master brightness also affects the filler.
    // Reduce the pre-fade color; presentation applies master brightness once.
    if (averagePass) {
        color.a = 1.0;
        return;
    }
    float masterLine = ((topScreen == 1 ? 1.0 : 0.5) - fragTexCoord.y) * 384.0;
    if (vignetteStrength > 0.0) {
        if (((vignetteKeepLayers >> currentBgDrawn) & 1) == 0) {
            vec2 at = vec2(uiCoord.x * 256.0, masterLine);
            float distance = length(at - vignette.xy);
            color.rgb *= 1.0 - vignetteStrength * smoothstep(vignette.z, vignette.w, distance);
        }
    }
    if (heldScreenWeight > 0.0 && masterLine >= float(heldScreenFirstLine)) {
        vec3 held = texelFetch(heldScreenTexture, ivec2(gl_FragCoord.xy), 0).rgb;
        color.rgb = mix(color.rgb, held, heldScreenWeight);
    }
    if (masterLine < float(masterBrightFirstLine)) {
        // Lit strip: no master brightness.
    } else if(inMasterBrightMode == 1) {
        // brightness up
        color.r = color.r + ((1.0 - color.r) * (inMasterBrightFactor/16.0));
        color.g = color.g + ((1.0 - color.g) * (inMasterBrightFactor/16.0));
        color.b = color.b + ((1.0 - color.b) * (inMasterBrightFactor/16.0));
    } else if(inMasterBrightMode == 2) {
        // brightness down
        color.r = color.r - (color.r * (inMasterBrightFactor / 16.0));
        color.g = color.g - (color.g * (inMasterBrightFactor / 16.0));
        color.b = color.b - (color.b * (inMasterBrightFactor / 16.0));
    }
    if (filler && presentationWidth > borderWidth) {
        // Match the capped gradient at the join, then reach black with zero
        // slope at both ends. Apply after master brightness to keep the outer
        // window edge black during white transitions too.
        float x = abs(fragTexCoord.x - 0.5) * presentationWidth;
        float fade = smoothstep(borderWidth * 0.5, presentationWidth * 0.5, x);
        color.rgb *= 1.0 - fade;
    }
}
)""
