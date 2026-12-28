#ifndef SIM_H
#define SIM_H
#include <nitro.h>
#include <nitro/types.h>
#include <nitro/gx/gx_vramcnt.h>
#include <SDL2/SDL.h>
#include <simulator/config/sim_config.h>
#include <simulator/sim_debug.h>

#include "simulator/assert.h"

#define SIM_NDS_SCREEN_WIDTH 256
#define SIM_NDS_SCREEN_HEIGHT 192
#define SIM_FIELD_SPRITE_WIDTH 448

#define SIM_NDS_SCREEN_SCALE_FACTOR 4
#define SIM_NDS_WINDOW_SCALE_FACTOR 2

typedef struct WIN_snd_channel_info {
	u8 playing;
	u32 preLoopLen;
	u32 preLoopSamples;
	u32 loopLen;
	u32 loopSamples;
	u32 alarms_bitfield;
	u32 audio_len;
	u32 total_audio_len;
	u32 total_num_samples;
	u8 * audio_pos;
	u8 * audio_data;
	u8 inLoop;
	u32 posPreLoop;
	u32 posInLoop;
	u32 pos;
	u8 stream[500000];
	u8 resampStream[1800000];
	SDL_AudioStream * sdlStream;
	u32 streamSampleRate;
	double pitchRatio;
	u32 prevTimer;
	u8 pitchBend;
} WIN_snd_channel_info;

typedef struct WIN_snd_alarm_info {
	u32 alarmNo;
	u32 time;
	u32 period;
	u32 id;
	pthread_t thread;
	u8 isRunning;
} WIN_snd_alarm_info;

#ifdef __cplusplus
extern "C" {
#endif

void SIM_PreRenderVBlank(void);
void SIM_PostRenderVBlank(void);
void SIM_procPXI(void);
void SIM_procPXI7to9(void);
int SIM_procPxiThread( void * arg );
void SIM_PostPxiThread();
int SIM_procPxi7to9Thread( void * arg );
void SIM_PostPxi7to9Thread();
int SIM_procOSThreadThread( void * arg );
void SIM_procThread(void);
void SIM_pxiInit(void);
void * SIM_Render(void *arg);
void * SIM_RenderInit(void * arg);
void SIM_SetInternalResolutionAfterRender(int scale);
// Applied after presentation; only the 3D target is multisampled.
void SIM_Set3DAntialiasing(BOOL enabled);
int SIM_Get3DAntialiasingSamples(void);
// Material packs may need the field camera even when weather and shadows are off.
BOOL SIM_HasMaterialShader(void);
void SIM_SetLightingCorrection(BOOL enabled);
// Analytic field primitives; zero restores ordinary model rendering.
void SIM_SetFieldEffect(int mode, float phase);
// Effects 40 to 42 are for caves. 40 draws the rings a drop makes on water and
// 41 a puddle on stone; the phase is the seconds since the drop fell. Their
// quads lie on the ground around it and reach this far each way, in world
// units. 42 is light falling in through an opening, along s.
#define SIM_DRIP_REACH 16
#define SIM_DRIP_PUDDLE 10
// As above; bloom weights the light an emissive material adds to the bloom.
void SIM_SetFieldEmissiveEffect(int mode, float phase, float bloom);
// The contact shadow (effect 1) under the character whose cast shadow
// (effect 23) is drawn next: its world center, radii, the slope of its plane
// (height per unit x and z) and its strength. Where they overlap, the darker
// of the two shows instead of both. Needs SIM_SetFieldWorld; zero strength
// turns it off.
void SIM_SetFieldContactShadow(const float center[3], float radiusX, float radiusZ, float slopeX, float slopeZ, float strength);
// corners packs four 0-255 shore weights per tile, clockwise from the -x/-z corner.
void SIM_DrawWaterTiles(const VecFx32 *tiles, const u32 *corners, int count, float phase, const MtxFx43 *view, const MtxFx44 *projection);
void SIM_SetWaterProfiling(BOOL enabled);
float SIM_GetWaterGpuMs(void);
u64 SIM_VisualClockNs(void);
void SIM_SetFieldEmissionDebug(BOOL enabled);
// Blurs emissive field materials into the world layer; zero disables.
void SIM_SetFieldBloom(float strength);
// Field opts in for each frame. Other scenes return to neutral shading.
void SIM_SetFieldAtmosphere(float fogR, float fogG, float fogB, float strength, float start, float end);
// Lets the field shader recover each pixel's world position this frame:
// worldFromClip maps (clip x, clip y, clip w) to world units as a row-major
// 3x3 matrix plus offset; camera is the camera's world position; time (in
// seconds) animates weather. Perspective views only.
void SIM_SetFieldWorld(const float worldFromClip[9], const float offset[3], const float camera[3], float time);
// Water surfaces (field effect 27) mirror lamps, windows and signs, on screen
// or not, as the previous field frame drew them. Call once per field frame,
// before drawing it, after SIM_SetFieldWorld; FALSE stops it.
void SIM_SetFieldWaterReflection(BOOL enabled);
// Rain on world surfaces for this field frame (0: dry). Needs SIM_SetFieldWorld.
void SIM_SetFieldWetness(float wetness);
// How that rain looks. Without this call the ground is only wet.
#define SIM_RAIN_STEPS 6
typedef struct SIMRain {
    float fill; // how far the puddles have filled, 0 to 1; see SIM_SetFieldPuddles
    float storm; // 0 in light rain to 1 in a thunderstorm
    float flash; // lightning, 0 to 1
    float drift[2]; // how far the gusts have carried the rain, in world units along x and z
    float sky[3]; // what the puddles mirror where nothing stands behind them, as shown on screen
    // Under a Z buffer, the view's depth (-1 to 1) at a clip w is depth[0] + depth[1] / w, or for sprites, drawn
    // with a bias, depth[0] + (depth[1] + depth[2]) / w.
    float depth[3];
    // Rings where someone stepped into a puddle: world x and z, age (0 to 1, more: none) and strength.
    float steps[SIM_RAIN_STEPS][4];
} SIMRain;
void SIM_SetFieldRain(const SIMRain *rain);
// Where puddles form on the ground (field effect 26), as a wrapping window of
// SIM_PUDDLE_CHUNKS_X x SIM_PUDDLE_CHUNKS_Z chunks of 512 world units: chunk
// (x, z) of the world goes into slot (x mod SIM_PUDDLE_CHUNKS_X, z mod
// SIM_PUDDLE_CHUNKS_Z). Each cell of a chunk, row by row, holds how deep a
// puddle gets there; those deeper than 1 - SIMRain.fill (as 0 to 255) are full.
#define SIM_PUDDLE_CELL 2 // world units
#define SIM_PUDDLE_CHUNKS_X 3
#define SIM_PUDDLE_CHUNKS_Z 2
void SIM_SetFieldPuddles(int slotX, int slotZ, const u8 *depth);
// Puddles mirror what stands behind them. Keeps the scene as drawn so far for
// the next field frame's puddles: call it after the sprites and before the
// falling rain.
void SIM_CaptureFieldScene(void);
// Drifting mist that hugs the ground below a world height (base) and thins
// out over depth units above it. Needs SIM_SetFieldWorld.
void SIM_SetFieldMist(float r, float g, float b, float strength, float base, float depth);
// Pools of light falling through a forest canopy for this field frame, and the
// tint of the shade between them (strength 0: none). The light moves slantX
// and slantZ world units along the ground per unit it descends. Needs
// SIM_SetFieldWorld.
void SIM_SetFieldCanopy(const float light[3], const float shade[3], float strength, float slantX, float slantZ);
// The pool of a cell of the canopy, SIM_CANOPY_CELL world units across: its
// center on the ground and its radius. FALSE where the canopy is closed
// or the gap too small.
// Field effect 36 draws a shaft of light, s running down it and t across.
#define SIM_CANOPY_CELL 88
BOOL SIM_CanopyPool(int cellX, int cellZ, float *x, float *z, float *radius);
// Brackets drawing world geometry (terrain and buildings), which weather
// such as rain affects, as opposed to sprites and overlays.
void SIM_SetFieldSurface(BOOL surface);
// Field color grade, applied to the 3D world before fog and bloom; emissive
// materials bypass it. Identity: tints of 1, exposure, saturation, contrast 1.
void SIM_SetFieldGrade(const float shadows[3], const float highlights[3], float exposure, float saturation, float contrast);
// A battle arena drawn in high resolution. Four field effects shade its
// polygons from their world position, so they need SIM_SetFieldWorld: 30 the
// backdrop's level ground (phase 0: its texture is a gradient from the
// horizon, row by row, of which each row's mean color is used; phase 1: its
// texture as mapped, smoothed), 31 the sky around it (phase 1: without the
// clouds, for anything else that only needs smoothing), 32 a platform and 33
// grass cards (phase 1: stationary scenery). 34 draws a polygon as it is. All five take the arena's
// shadows. 35 draws a sprite as its image in the ground: its polygons are the
// sprite's, turned over below the ground (y 0), and show where the ground is
// seen through them, blended over it as SIMArena.mirror says. They are drawn
// at once, whatever their alpha, so draw them after the ground and before
// what stands on it. The models' own textures give the colors, so their palette
// fades and lighting carry over; the detail textures add what their
// resolution lacks.
#define SIM_ARENA_TEXTURES 3
#define SIM_ARENA_SHADOWS 8
#define SIM_ARENA_SCENE_COURT 64 // Polished room with a circular illuminated court
enum {
    SIM_ARENA_GROUND_PLAIN, // the model's colors, smoothed
    SIM_ARENA_GROUND_DETAIL, // with detail texture 0
    SIM_ARENA_GROUND_TILES, // with detail texture 0 cut into slabs
    SIM_ARENA_GROUND_WATER, // open water: swell that mirrors the sky, and foam around the platforms
};
enum {
    SIM_ARENA_SKY_PLAIN, // the model's colors, smoothed
    SIM_ARENA_SKY_CLOUDS, // with drifting clouds, and their shadows on the ground
    SIM_ARENA_SKY_HAZE, // cool a bright sky in pixel scenery, without clouds
    SIM_ARENA_SKY_BANDED, // pixel clouds on a sky averaged across each row
    SIM_ARENA_SKY_MEADOW, // rolling hills and a shared meadow palette
};
typedef struct SIMArena {
    float time; // seconds; animates wind, clouds and water
    float wind[3]; // direction x and z, strength
    float ground[4]; // SIM_ARENA_GROUND_*, the detail texture's size in world units, its strength, the ground's radius
    float sky[4]; // SIM_ARENA_SKY_*, cloud cover (0 to 1), cloud base height, reserved
    float platforms[2][4]; // center x and z, radius, 1 if shown
    float platform[4]; // 1 with detail texture 1, the texture's size in world units, its strength, and with grass around the platforms the share of their radius their patch ends at (0: the whole model is drawn)
    float grass[4]; // tip color r, g, b and how much of it the blades take
    // The ground as a mirror (field effect 35): how much of an image it shows (0: none, and no gloss on slabs), the
    // height up to which it shows what stands on it, how much ripples break the image up (0: a still floor), and 1
    // if the platforms mirror as the ground does
    float mirror[4];
    // For field effect 35 under a Z buffer: the view's depth (-1 to 1) at a clip w is depth[0] + depth[1] / w
    float depth[2];
    float scenery[3]; // BW field ID or SIM_ARENA_SCENE_* (0 disables scenery), fade 0..1, target RGB555
    // Soft shadows on the arena, ellipses on the ground: center x, z, the direction of the long axis x, z (a unit
    // vector), half length, half width, strength (0 to 1)
    int shadowCount;
    float shadows[SIM_ARENA_SHADOWS][7];
} SIMArena;
// An arena texture (0: ground, 1: platforms, 2: pixel scenery), RGBA, 4 bytes a
// texel; NULL frees it. It stays until replaced.
void SIM_SetArenaTexture(int slot, const u8 *rgba, int width, int height);
// This frame's arena. Call before drawing with the arena's field effects.
void SIM_SetArena(const SIMArena *arena);
// The texture coordinate (0 to 1 across the texture) the ground polygons
// drawn with field effect 30 since SIM_SetArena have at a world position.
// FALSE where none of them covers it.
BOOL SIM_GetArenaGroundCoord(float x, float z, float *s, float *t);
int SIM_runNitroOSThread(void * thread);
void * SIM_sndAlarm(void * arg);
void SIM_u16ToRGB( u16 in, u8 * r, u8 *g, u8 * b );
SIM_config_type * SIM_GetConfigPtr();
// Field rendering opts in each logic frame; all other scenes use 4:3.
// Returns the logical width for the matching projection (256..448).
u32 SIM_SetFieldWidescreen(BOOL enabled);
// Repair isolated native-resolution terrain raster gaps for this field frame.
void SIM_SetFieldCoverageRepair(BOOL enabled);
// Wide 2D UI: the main engine's text BG layers and all of its sprites draw
// across the whole single-screen view (top_only layout), not only the native
// 256 dots. Returns the logical width (256..448); the native screen stays
// centered, so native x = view x - (width - 256) / 2. Text BG layers with
// 512-dot-wide screens show the rest of their wrap there (others leave the
// sides to the backdrop), and sprite X uses OAM's 9-bit range. The 3D layer keeps its native 256 dots; see the offset.
// Apps opt in on entry and pass FALSE on exit.
u32 SIM_SetWideUI(BOOL enabled);
// Wide UI: main BG `layer` draws as a smooth gradient across the whole view at
// window resolution instead of its tiles. `field` holds width x height ramp
// positions (0: the first ramp color, 65535: the last) stretched over the view
// and the screen's 192 lines, sampled bilinearly. `entries` are the ramp's BG
// palette entries (palette * 16 + index), read each frame, so palette fades
// apply. The layer stays opaque and keeps its priority, window and blending.
// The data is copied. A NULL field turns it off; apps do so on exit.
// Wide UI: the 3D layer spans the whole view instead of the native 256 dots.
// Projections keep their native horizontal scale, so the middle 256 dots look
// as before and the sides show more of the scene. Off again with SIM_SetWideUI(FALSE).
void SIM_SetWideUI3D(BOOL enabled);
// Darkens the main screen around (x, y), in native dots (x may lie in a wide
// view's margins): untouched within `inner` dots, by `strength` (0..1) from
// `outer` dots on, eased between. Dots whose top layer is in keepLayers
// (GX_PLANEMASK_BG0..OBJ) stay at full brightness. A strength of 0 turns it off.
void SIM_SetVignette(float x, float y, float inner, float outer, float strength, u32 keepLayers);
void SIM_SetWideUISmoothBg(int layer, const u16 *field, u32 width, u32 height, const u16 *entries, u32 numEntries);
typedef enum SIMMenuBackgroundMode {
    SIM_MENU_BACKGROUND_EXTEND_EDGES,
    SIM_MENU_BACKGROUND_EXTEND_TOP_RIGHT,
    SIM_MENU_BACKGROUND_EXTEND_LEFT_EDGE,
    SIM_MENU_BACKGROUND_PAD_BORDERS,
    SIM_MENU_BACKGROUND_REPEAT_BOTTOM_RIGHT_STRIP,
} SIMMenuBackgroundMode;

// Extend the selected GX_PLANEMASK_BG* layers in the single-screen layout.
// EXTEND_TOP_RIGHT fills both margins with the layer's top-right pixel.
// REPEAT_BOTTOM_RIGHT_STRIP tiles the bottom eight pixels of the rightmost column in both margins.
// PAD_BORDERS moves the paper borders to the view edges and repeats the
// adjacent 8-dot strips of the background to fill the new space.
// Use SIM_MENU_BACKGROUND_BACKDROP to extend only the backdrop color.
// Pass a layer mask of 0 on exit.
#define SIM_MENU_BACKGROUND_BACKDROP (1 << 4)
void SIM_SetMenuBackground(BOOL isSub, u32 layers, SIMMenuBackgroundMode mode);
// Shift the native-width 3D layer this many dots right (clamped to +-96)
// within the wide UI view, e.g. to put 3D Pokémon sprites in a side panel.
void SIM_SetWideUI3DOffset(int dots);
// Main-engine master brightness leaves the scanlines above this one at full
// brightness (0, the default, darkens them all), e.g. to keep a menu strip lit
// while the screen below fades. Apps set it back to 0 when they are done.
void SIM_SetMasterBrightnessFirstLine(u32 line);
// Main-screen crossfades. SIM_HoldMainScreen takes a snapshot of the next
// presented main screen and keeps showing it on the scanlines from firstLine
// down (the ones above stay live), so an app can rebuild the screen out of
// sight; SIM_IsMainScreenHeld turns TRUE once the snapshot is up. Master
// brightness still applies to the snapshot. SIM_ReleaseMainScreen blends from
// the snapshot to the live screen over the given frames (0 cuts at once).
void SIM_HoldMainScreen(u32 firstLine);
BOOL SIM_IsMainScreenHeld(void);
void SIM_ReleaseMainScreen(u32 frames);
// Moves a hold's first line, e.g. to 0 when the strip above it goes away too:
// those scanlines then show the snapshot's copy of them.
void SIM_SetHeldMainScreenFirstLine(u32 firstLine);
#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
void SIM_ResetVirtualTextureAddresses(void);
void *SIM_GetExtendedTextureStorage(u32 address, u32 size);
u32 SIM_EncodeTextureAddress(u32 parameter, u32 baseAddress);
u32 SIM_DecodeTextureAddress(u32 *parameter);
#endif
// Repeat seamless weather BG2 textures across the wide field viewport.
void SIM_SetFieldOverlayTiled(BOOL enabled);
// Stretch a main-engine BG screen mask across the field viewport; -1 disables.
// Sprites and the 3D scene keep their original coordinates.
void SIM_SetFieldTransitionMask(int layer);
// Carry a main-engine BG layer's edge dots on into the wide field viewport's
// sides on screen rows [firstRow, endRow), as for a band across the screen
// (the BW2 battle's message window). layer -1 turns it off.
void SIM_SetFieldEdgeRows(int layer, int firstRow, int endRow);
// Extend the opaque cave mask across the wide field viewport.
void SIM_SetFieldDarknessMask(BOOL enabled);
// Extend the HM cut-in band without stretching its sprites.
void SIM_SetFieldMoveCutIn(BOOL enabled);
// Extend the Gym Leader's scrolling BG3 banner into single-screen side areas.
void SIM_SetTrainerBannerWide(BOOL enabled);
// Scale screen-fade window masks to the current viewport, per DS engine.
void SIM_SetScreenFadeWindows(BOOL main, BOOL sub);
// Register/unregister a MAIN OBJ VRAM range containing seamless field particles.
void SIM_SetFieldTiledSpriteRange(u32 address, u32 size, BOOL enabled);
// Continue selected field sprites past the native screen edges without repeating.
void SIM_SetFieldWideSpriteRange(u32 address, u32 size, BOOL enabled);
// Continue league banner sprites into the wide viewport using their 16-dot,
// 12-color palette ramp. Border colors and transparent pixels are preserved.
void SIM_SetFieldSpriteEdgeRange(u32 address, u32 size, BOOL enabled);
u64 SIM_GetRenderFrameTime();
// Session-only, nonblocking whole-frame GPU timing on the render context.
void SIM_SetRenderGpuProfiling(BOOL enabled);
float SIM_GetRenderGpuMs(void); // -1 until a result is available.
int SIM_GetRenderGpuSampleAge(void);
const char *SIM_GetGraphicsRenderer(void);
u64 SIM_GetFullFrameTime();
const char * SIM_GetLibntrGitHash();
const char * SIM_GetProjectGitHash();
SDL_Window * SIM_GetSDLWindow();
// Read a virtual pointer on the centered 256x192 canvas in single-screen overlays.
BOOL SIM_ReadTouchCursor(int *x, int *y, BOOL *down);
// Stands in for the console reset, which OS_ResetSystem cannot do on PC: exits normally, then
// starts the program again with this OS_GetResetParameter value. Returns while that is pending.
void SIM_RequestRestart(u32 resetParameter);

extern GXVRamTex s_SIM_GXVRamTex;
extern GXVRamTexPltt s_SIM_GXVRamTexPltt;
extern GXVRamBGExtPltt s_SIM_GXBgExtPltt;
extern GXVRamSubBGExtPltt s_SIM_GXSubBgExtPltt;

extern SNDSharedWork * win_SNDi_SharedWork;

extern void * win_snd_channel_bufs[32];
extern WIN_snd_channel_info win_snd_channels[32];
extern WIN_snd_channel_info win_sndi_channels[16];
extern WIN_snd_alarm_info win_snd_alarms[32];

#ifdef __cplusplus
}
#endif

#endif
