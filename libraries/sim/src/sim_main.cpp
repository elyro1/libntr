extern "C" void NitroMain();
extern "C" int NitroSpMain(void *arg);
#define SDL_MAIN_HANDLED
#define _POSIX_C_SOURCE 199309L

#include <string>
#include <mutex>
#include <atomic>
#include <vector>
#include <unordered_map>
#include <pthread.h>
#include <SDL2/SDL.h>
#include <SDL2/SDL_events.h>

#ifdef SDK_BUILD_NX
#include <glad/glad.h>
#else
#include <simulator/glad/glad.h>
#endif
#include <chrono>
#include <math.h>
#include <nitro/gx/g3.h>
#include <nitro/gx/gx_load.h>
#include <nitro/gx/gx_vramcnt.h>
#include <nitro/hw/X86/ioreg.h>
#include <nitro/hw/X86/mmap_shared.h>
#include <nitro/os.h>
#include <nitro/pxi/common/fifo.h>
#include <simulator/config/sim_config.h>
#include <simulator/config/config_check.h>
#include <simulator/drawmsg.h>
#include <simulator/g3_draw.h>
#include <simulator/g3_handler.h>
#include <simulator/imgui/imgui.hpp>
#include <simulator/queue.h>
#include <simulator/sim.h>
#include <simulator/sim_3d_target.hpp>
#include <simulator/sim_bloom.hpp>
#include <simulator/sim_crash.h>
#include <simulator/sim_field_coverage.hpp>
#include <simulator/sim_scene_capture.hpp>
#include <simulator/sim_audio.h>
#include <simulator/sim_frame_pacer.h>
#include <simulator/sim_frame_profile.h>
#include <simulator/sim_gui.hpp>
#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
#include <simulator/sim_layered_fs.h>
#include <simulator/sim_ctrdg.h>
#endif
#include <simulator/sim_touch_cursor.hpp>
#include <simulator/sim_net.h>
#include <simulator/sim_shaders.hpp>
#include <simulator/simvariables.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "screenquads.h"

#ifdef SDK_BUILD_WIN64
#include <winsock2.h>
#include <windows.h>
#endif

#ifdef SDK_BUILD_LINUX
#include <signal.h>
#include <unistd.h>
#endif

#ifdef SDK_BUILD_NX
#include "switch.h"
#endif

#ifdef SDK_TRACY_ENABLE
#include "tracy/TracyC.h"
#endif

#include "sim_g2.h"
#include "git_info.h"

// Simulator configuration
SIM_config_type s_SIM_config = {};

// Thread
extern OSThreadInfo OSi_ThreadInfo;

static constexpr u32 s_MaxViewWidth = 448; // 192 * 21 / 9
static u32 s_WindowViewWidth = 256;
static float s_BorderPresentationWidth = 256.0f;
static u32 s_FieldViewWidth = 256;
static BOOL s_FieldOverlayTiled = FALSE;
static int s_FieldTransitionMask = -1;
static int s_FieldEdgeLayer = -1;
static int s_FieldEdgeRows[2];
static BOOL s_FieldDarknessMask = FALSE;
static BOOL s_FieldMoveCutIn = FALSE;
static BOOL s_TrainerBannerWide = FALSE;
static GLuint s_TrainerBannerTexture;
// SIM_SetWideUI: the requested wide 2D width (256 when off), the 3D layer's
// shift within it, and 512-dot textures of the main engine's text BGs.
static u32 s_WideUIWidth = 256;
static int s_WideUI3DOffset = 0;
// SIM_SetWideUI3D: the wide UI's 3D layer spans the view at native scale.
static BOOL s_WideUI3D = FALSE;
// SIM_SetVignette, main screen: center and radii in native dots, strength,
// and the layers it leaves alone.
static struct {
  float x = 0, y = 0, inner = 0, outer = 1, strength = 0;
  u32 keepLayers = 0;
} s_Vignette;
static GLuint s_WideBgTexture[4];
static u8 s_WideBgHalf[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
static BOOL s_ScreenFadeWindows[2] = {FALSE, FALSE};
// SIM_SetWideUISmoothBg: set by the game thread, uploaded by the render thread.
// Units 0-16 are taken; drivers with fewer units go without.
static constexpr GLint s_SmoothBgTexUnit = 17;
static bool s_SmoothBgAvailable = false;
static constexpr u32 s_SmoothBgMaxEntries = 32;
static std::mutex s_SmoothBgMutex;
static struct {
  int layer = -1;
  std::vector<float> field;
  u32 width = 0;
  u32 height = 0;
  u16 entries[s_SmoothBgMaxEntries];
  u32 numEntries = 0;
  bool dirty = false;
} s_SmoothBg;
static GLuint s_SmoothBgTexture;
static struct {
  BOOL isSub;
  u32 layers;
  SIMMenuBackgroundMode mode;
} s_MenuBackground = {};
// SIM_SetMasterBrightnessFirstLine: main-engine scanlines above it skip master brightness.
static u32 s_MasterBrightFirstLine = 0;
// SIM_HoldMainScreen: a copy of the presented frame, drawn over the live main
// screen from s_HeldFirstLine down with the weight s_HeldFadeLeft / s_HeldFadeFrames.
// The game thread requests; the render thread captures and fades.
static constexpr GLint s_HeldScreenTexUnit = 16;
static GLuint s_HeldScreenTexture;
static int s_HeldScreenSize[2];
static std::atomic<bool> s_HoldRequested{false};
static std::atomic<bool> s_HoldCaptured{false};
static std::atomic<u32> s_ReleaseFrames{0};
static std::atomic<bool> s_ReleaseRequested{false};
static std::atomic<u32> s_HeldFirstLine{0};
static u32 s_HeldFadeLeft = 0;
static u32 s_HeldFadeFrames = 0;
static int s_DrawableSize[2];
static bool s_HeldScreenAvailable = false;
static GLuint s_FieldParticlesTexture;
static constexpr GLint s_FieldParticlesTexUnit = 12;
static GLuint s_WindowMaskTexture;
static GLuint s_ScanlineBlendTexture;
static constexpr GLint s_WindowMaskTexUnit = 13;
static constexpr GLint s_ScanlineBlendTexUnit = 14;
static u8 s_FieldParticlesPixels[4 * SIM_FIELD_SPRITE_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];

static u32 s_TouchPanelCoords[4] = {}; // The bounding box of the touch screen

static bool WideUIActive() {
  return s_WideUIWidth > SIM_NDS_SCREEN_WIDTH;
}

// The single-screen width this frame presents: a wide field or UI, otherwise
// the native screen with its side border.
static float PresentedWidth() {
  const u32 wide = s_FieldViewWidth > s_WideUIWidth ? s_FieldViewWidth : s_WideUIWidth;
  if (wide <= SIM_NDS_SCREEN_WIDTH) return s_BorderPresentationWidth;
  // The view is rounded up to whole dots: crop the excess instead of leaving
  // bars. One sized for a previous window keeps its own width.
  return wide == s_WindowViewWidth ? fminf((float)wide, s_BorderPresentationWidth) : (float)wide;
}

// SND
#include <nitro/snd/common/work.h>
#include <nitro/snd/common/command.h>

#ifdef SDK_BUILD_WIN64
#define NANOTIME_IMPLEMENTATION
// Vendored; its Windows path compares LONGLONG with an unsigned constant.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "nanotime.h"
#pragma GCC diagnostic pop
#endif

#include <nitro/wm/ARM7/wm_sp.h>

// Graphics Debug Variables
u8 s_SIM_DBG_BGenable[4] = {1, 1, 1, 1};
u8 s_SIM_DBG_OAMenable = 1;
u8 s_SIM_DBG_BGSenable[4] = {1, 1, 1, 1};
u8 s_SIM_DBG_OAMSenable = 1;

u8 s_SIM_useWBuffer = 0;

static struct timespec s_SIM_lastFrameEnd;
static u64 sRenderFrameTime;
static u64 sFullFrameTime;
static bool sFastForwardActive = false;
#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
static unsigned char sExtendedTextures[4 * 1024 * 1024];
struct VirtualTexture { u32 address; u32 flags; };
static VirtualTexture sVirtualTextures[65536];
static std::unordered_map<u64, u16> sVirtualTextureIDs;
static std::mutex sVirtualTextureMutex;

extern "C" void SIM_ResetVirtualTextureAddresses(void) {
  // Finish queued draws before IDs can be reused by a new graphics pipeline.
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  // Content-keyed immutable textures remain valid across VRAM/address resets.
  std::lock_guard<std::mutex> lock(sVirtualTextureMutex);
  sVirtualTextureIDs.clear();
  memset(sVirtualTextures, 0, sizeof(sVirtualTextures));
}

extern "C" void *SIM_GetExtendedTextureStorage(u32 address, u32 size) {
  if (address < 0x80000 || address > sizeof(sExtendedTextures) ||
      size > sizeof(sExtendedTextures) - address) return nullptr;
  return sExtendedTextures + address;
}

extern "C" u32 SIM_EncodeTextureAddress(u32 parameter, u32 baseAddress) {
  const u32 address = baseAddress + ((parameter & 0xffff) << 3);
  if (address < 0x80000) return (parameter & ~0xffffU) | (address >> 3);
  const u32 flags = parameter & 0x3c000000;
  const u64 identity = ((u64)flags << 32) | address;
  std::lock_guard<std::mutex> lock(sVirtualTextureMutex);
  auto found = sVirtualTextureIDs.find(identity);
  u16 id;
  if (found != sVirtualTextureIDs.end()) id = found->second;
  else {
    if (sVirtualTextureIDs.size() >= 65535) { fprintf(stderr, "Virtual texture IDs exhausted\n"); abort(); }
    id = (u16)(sVirtualTextureIDs.size() + 1);
    sVirtualTextureIDs.emplace(identity, id);
    sVirtualTextures[id] = {address, flags};
  }
  return (parameter & ~0x3c00ffffU) | 0x20000000 | id;
}

extern "C" u32 SIM_DecodeTextureAddress(u32 *parameter) {
  if ((*parameter & 0x3c000000) == 0x20000000 && (*parameter & 0xffff)) {
    std::lock_guard<std::mutex> lock(sVirtualTextureMutex);
    const auto entry = sVirtualTextures[*parameter & 0xffff];
    if (entry.address) {
      *parameter = (*parameter & ~0x3c00ffffU) | entry.flags;
      return entry.address;
    }
  }
  return (*parameter & 0xffff) << 3;
}
#endif

static constexpr u64 sNormalFrameBudgetNs = 16600000;
static float sEffectiveSpeed = 1.0f;

extern "C" bool SIM_Autopilot_KeyHeld(SDL_Keycode key);

static void UpdateFastForward(SDL_Window *gameWindow) {
  const Uint8 *keys = SDL_GetKeyboardState(nullptr);
  const SDL_Keycode key = s_SIM_config.padSettings.fastForwardKey;
  const SDL_Scancode fastForwardKey = SDL_GetScancodeFromKey(key);
  sFastForwardActive = fastForwardKey != SDL_SCANCODE_UNKNOWN &&
                       !SIM_Net_IsActive() &&
                       !SIM::GUI::IsEnabled() &&
                       !ImGui::GetIO().WantCaptureKeyboard &&
                       !SIM::GUI::IsGameLogicPaused() &&
                       ((SDL_GetKeyboardFocus() == gameWindow && keys[fastForwardKey]) ||
                        SIM_Autopilot_KeyHeld(key));
  sEffectiveSpeed = sFastForwardActive
      ? SIM_Config_ValidateFastForwardMultiplier(s_SIM_config.fastForwardMultiplier)
      : 1.0f;
  SIM_Audio_SetFastForwardMultiplier(sEffectiveSpeed);

  // Override VSync only while speeding up; keep the saved setting intact.
  const int swapInterval = sFastForwardActive ? 0 : s_SIM_config.vsyncInterval;
  if (SDL_GL_GetSwapInterval() != swapInterval) {
    SDL_GL_SetSwapInterval(swapInterval);
  }
}

static SIM_FramePacer sFramePacer;
static u64 FrameClockNs() {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (u64)now.tv_sec * 1000000000 + now.tv_nsec;
}
static void WaitForFrameDeadline(u64 deadline) {
  u64 now = FrameClockNs();
  while (now < deadline) {
    const u64 remaining = deadline - now;
    // Coarse sleep, then short yields. Never derive the next deadline from
    // how late the OS happened to wake this frame.
    SDL_Delay(remaining > 2000000 ? (remaining / 1000000) - 1 : 0);
    now = FrameClockNs();
  }
}

// GPU timer results are read asynchronously; no glFinish or blocking query read.
struct GPUFrameQuery { GLuint id = 0; u64 frame = 0; bool pending = false; };
static GPUFrameQuery sGPUQueries[8];
static int sGPUWrite, sGPURead, sGPUActive = -1;
static u64 sGPUFrame;
static bool sLiveGPUProfiling;
static bool sGPUHasResult;
static u64 sLastGPUFrame, sLastGPUNs;
void SIM_SetRenderGpuProfiling(BOOL enabled) {
  if (enabled && !sLiveGPUProfiling) sGPUHasResult = false;
  sLiveGPUProfiling = enabled != FALSE;
}
float SIM_GetRenderGpuMs(void) {
  return sGPUHasResult ? (float)(sLastGPUNs / 1000000.0) : -1.0f;
}
int SIM_GetRenderGpuSampleAge(void) {
  return sGPUHasResult ? (int)(sGPUFrame - sLastGPUFrame) : -1;
}
const char *SIM_GetGraphicsRenderer(void) {
  return (const char *)glGetString(GL_RENDERER);
}
static bool GPUProfileEnabled() {
  static const bool enabled = [] { const char *value = getenv("PLATINUM_GPU_TRACE"); return value && *value == '1'; }();
  return sLiveGPUProfiling || (enabled && SIM_ProfileEnabled());
}
static void EndGPUProfile() {
  if (!GPUProfileEnabled() && sGPUActive < 0) return;
  if (sGPUActive >= 0) {
    glEndQuery(GL_TIME_ELAPSED);
    sGPUQueries[sGPUActive].pending = true;
    sGPUWrite = (sGPUActive + 1) % 8;
    sGPUActive = -1;
  }
  SIM_ProfileSet(SIM_PROFILE_GPU_NS, 0);
  GPUFrameQuery &query = sGPUQueries[sGPURead];
  if (query.pending) {
    GLint ready = 0;
    glGetQueryObjectiv(query.id, GL_QUERY_RESULT_AVAILABLE, &ready);
    if (ready) {
      GLuint64 elapsed = 0;
      glGetQueryObjectui64v(query.id, GL_QUERY_RESULT, &elapsed);
      sLastGPUNs = elapsed;
      sLastGPUFrame = query.frame;
      sGPUHasResult = true;
      SIM_ProfileSet(SIM_PROFILE_GPU_NS, elapsed);
      SIM_ProfileSet(SIM_PROFILE_GPU_FRAME, query.frame);
      query.pending = false;
      sGPURead = (sGPURead + 1) % 8;
    }
  }
  sGPUFrame++;
}
static void BeginGPUProfile() {
  if (!GPUProfileEnabled() || sGPUQueries[sGPUWrite].pending) return;
  GPUFrameQuery &query = sGPUQueries[sGPUWrite];
  if (!query.id) glGenQueries(1, &query.id);
  query.frame = sGPUFrame;
  glBeginQuery(GL_TIME_ELAPSED, query.id);
  sGPUActive = sGPUWrite;
}

static constexpr auto SteamDeckWidth = 1280;
static constexpr auto SteamDeckHeight = 800;

u8 bg0tex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 bg1tex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 bg2tex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 bg3tex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 bg0stex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 bg1stex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 bg2stex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 bg3stex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];

u8 oam0Tex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 oam1Tex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 oam2Tex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 oam3Tex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 oam0sTex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 oam1sTex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 oam2sTex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 oam3sTex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 objWindowTex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];
u8 objWindowsTex[4 * SIM_NDS_SCREEN_WIDTH * SIM_NDS_SCREEN_HEIGHT * 2];

u32 OBJLine[2][256];
u8 OBJWindow[2][256];

GXVRamTex s_SIM_GXVRamTex;
GXVRamTexPltt s_SIM_GXVRamTexPltt;
GXVRamBGExtPltt s_SIM_GXBgExtPltt;
GXVRamSubBGExtPltt s_SIM_GXSubBgExtPltt;

// 4MB! can we reduce this?
u8 s_SIM_g3tex[4 * 1024 * 1024];

// FBOs
static GLuint g3FrameBuffer;
static GLuint g2FrameBuffer;
static GLuint s_SideAverageFramebuffer;
static GLuint s_SideAverageTexture;
static bool s_SideAverageReady;
static constexpr GLint s_SideAverageTexUnit = 10;

// Texture Objects
GLuint s_bgTextureId[4];
GLuint s_objTextureId[5];
static GLuint g2TextureId;
static GLuint g3RenderTextureId;
static GLuint g3FogTextureId;
static GLuint g3EmissionTextureId;
static GLuint dummyScreenTextureId;
static GLuint objWindowTextureId;

GLint s_bgTexUnits[] = {0, 1, 2, 3};
static GLint s_objTexUnits[] = {4, 5, 6, 7, 8};
static GLint s_objWindowTexUnit = 9;

// Shader Programs
GLuint g3shaderProgramID;
static GLuint g2shaderProgramID;

// VAOs
static GLuint g2vertexArray;

// VBOs
static GLuint g2vertexBuffer;

// RBOs
static GLuint g3RenderBufferId;
static SIM3DTarget s3DTarget;
static SIMBloom sBloom;
static SIMFieldCoverage sFieldCoverage;
static bool sFieldCoverageApplied = false;
static constexpr GLint s_BloomTexUnit = 15;
static float sBloomRequested, sBloomApplied;
static bool sAntialiasRequested = false;
static bool sAntialiasApplied = false;

void SIM_Set3DAntialiasing(BOOL enabled) {
  sAntialiasRequested = enabled != FALSE;
}

int SIM_Get3DAntialiasingSamples(void) { return s3DTarget.Samples(); }
void SIM_SetLightingCorrection(BOOL enabled) { G3SIM_SetLightingCorrection(enabled); }
void SIM_SetFieldEffect(int mode, float phase) { G3SIM_SetFieldEffect(mode, phase); }
void SIM_SetFieldEmissiveEffect(int mode, float phase, float bloom) { G3SIM_SetFieldEmissiveEffect(mode, phase, bloom); }
void SIM_SetFieldContactShadow(const float center[3], float radiusX, float radiusZ, float slopeX, float slopeZ, float strength) {
  const float shadow[8] = { center[0], center[1], center[2], strength, radiusX, radiusZ, slopeX, slopeZ };
  G3SIM_SetFieldContactShadow(shadow);
}
void SIM_DrawWaterTiles(const VecFx32 *tiles, const u32 *corners, int count, float phase, const MtxFx43 *view, const MtxFx44 *projection)
{
    G3SIM_DrawWaterTiles(tiles, corners, count, phase, view, projection);
}
void SIM_SetWaterProfiling(BOOL enabled)
{
    G3SIM_SetWaterProfiling(enabled);
}
float SIM_GetWaterGpuMs(void)
{
    return G3SIM_GetWaterGpuMs();
}
u64 SIM_VisualClockNs(void)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void SIM_SetFieldBloom(float strength)
{
    sBloomRequested = strength > 0 ? strength : 0;
}

void SIM_SetFieldEmissionDebug(BOOL enabled)
{
    glProgramUniform1i(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "fieldEmissionOnly"), enabled ? 1 : 0);
}

static void SetFieldGradeUniforms(const float shadows[3], const float highlights[3], float exposure, float saturation, float contrast) {
  glProgramUniform3f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "gradeShadows"), shadows[0], shadows[1], shadows[2]);
  glProgramUniform3f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "gradeHighlights"), highlights[0], highlights[1], highlights[2]);
  glProgramUniform3f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "gradeParams"), exposure, saturation, contrast);
}

static void ResetFieldGrade() {
  const float one[3] = {1, 1, 1};
  SetFieldGradeUniforms(one, one, 1, 1, 1);
}

void SIM_SetFieldGrade(const float shadows[3], const float highlights[3], float exposure, float saturation, float contrast) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  SetFieldGradeUniforms(shadows, highlights, exposure, saturation, contrast);
}

// The field camera of this frame, for collecting reflected lights.
static float sFieldWorldFromClip[9], sFieldWorldOffset[3];
static bool sFieldCoverageRepair = false;
void SIM_SetFieldCoverageRepair(BOOL enabled) {
  sFieldCoverageRepair = enabled;
}
void SIM_SetFieldWorld(const float worldFromClip[9], const float offset[3], const float camera[3], float time) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  memcpy(sFieldWorldFromClip, worldFromClip, sizeof(sFieldWorldFromClip));
  memcpy(sFieldWorldOffset, offset, sizeof(sFieldWorldOffset));
  glProgramUniform1i(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "fieldWorld"), 1);
  glProgramUniform1f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "fieldTime"), time);
  glProgramUniformMatrix3fv(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "worldFromClip"), 1, GL_TRUE, worldFromClip);
  glProgramUniform3fv(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "worldFromClipOffset"), 1, offset);
  glProgramUniform3fv(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "cameraWorld"), 1, camera);
}
void SIM_SetFieldWaterReflection(BOOL enabled) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  G3SIM_SetFieldEmitterCollection(enabled, sFieldWorldFromClip, sFieldWorldOffset);
}
void SIM_SetFieldWetness(float wetness) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  glProgramUniform1f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "fieldWetness"), wetness);
}
// Rain. The puddles' textures keep their own units, past the arena's.
static constexpr GLint s_SceneColorTexUnit = 20, s_SceneDepthTexUnit = 21, s_PuddleTexUnit = 22, s_SceneSpritesTexUnit = 23;
static SIMSceneCapture sSceneCapture;
static GLuint sPuddleTexture;
// The captured scene: its camera, and whether this or the last frame has one.
static struct {
  bool current, last;
  bool wBuffer;
  float worldFromClip[9], offset[3];
  GLint viewport[4];
} sCapturedScene;

void SIM_CaptureFieldScene(void) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  const int scale = s_SIM_config.internalResolutionScale;
  sCapturedScene.current = sSceneCapture.Run(s3DTarget.DrawFramebuffer(g3FrameBuffer), g3FrameBuffer, s_MaxViewWidth, SIM_NDS_SCREEN_HEIGHT, scale);
  sCapturedScene.wBuffer = s_SIM_useWBuffer;
  memcpy(sCapturedScene.worldFromClip, sFieldWorldFromClip, sizeof(sFieldWorldFromClip));
  memcpy(sCapturedScene.offset, sFieldWorldOffset, sizeof(sFieldWorldOffset));
  glGetIntegerv(GL_VIEWPORT, sCapturedScene.viewport);
  for (GLint &value : sCapturedScene.viewport) value /= scale;
}

void SIM_SetFieldPuddles(int slotX, int slotZ, const u8 *depth) {
  constexpr int cells = 512 / SIM_PUDDLE_CELL;
  if (slotX < 0 || slotX >= SIM_PUDDLE_CHUNKS_X || slotZ < 0 || slotZ >= SIM_PUDDLE_CHUNKS_Z) return;
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  glActiveTexture(GL_TEXTURE0 + s_PuddleTexUnit);
  if (!sPuddleTexture) {
    const std::vector<u8> dry(cells * SIM_PUDDLE_CHUNKS_X * cells * SIM_PUDDLE_CHUNKS_Z);
    glGenTextures(1, &sPuddleTexture);
    glBindTexture(GL_TEXTURE_2D, sPuddleTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, cells * SIM_PUDDLE_CHUNKS_X, cells * SIM_PUDDLE_CHUNKS_Z, 0, GL_RED, GL_UNSIGNED_BYTE, dry.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  }
  glBindTexture(GL_TEXTURE_2D, sPuddleTexture);
  glTexSubImage2D(GL_TEXTURE_2D, 0, slotX * cells, slotZ * cells, cells, cells, GL_RED, GL_UNSIGNED_BYTE, depth);
  glActiveTexture(GL_TEXTURE0);
}

void SIM_SetFieldRain(const SIMRain *rain) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  const GLuint program = g3shaderProgramID;
  const auto location = [program](const char *name) { return glGetUniformLocation(program, name); };
  glProgramUniform4f(program, location("rain"), sPuddleTexture ? rain->fill : 0, rain->storm, rain->flash, 1);
  glProgramUniform2fv(program, location("rainDrift"), 1, rain->drift);
  glProgramUniform3fv(program, location("rainSky"), 1, rain->sky);
  glProgramUniform4fv(program, location("rainSteps"), SIM_RAIN_STEPS, &rain->steps[0][0]);
  // Last frame's scene, seen from last frame's camera.
  const bool scene = sCapturedScene.last;
  glProgramUniform1i(program, location("sceneReady"), scene);
  const GLint units[] = { s_SceneColorTexUnit, s_SceneDepthTexUnit, s_PuddleTexUnit, s_SceneSpritesTexUnit };
  const GLuint textures[] = { sSceneCapture.Color(), sSceneCapture.Depth(), sPuddleTexture, sSceneCapture.Sprites() };
  const char *const samplers[] = { "sceneColor", "sceneDepth", "puddleDepth", "sceneSprites" };
  for (int i = 0; i < 4; i++) {
    glProgramUniform1i(program, location(samplers[i]), units[i]);
    glActiveTexture(GL_TEXTURE0 + units[i]);
    glBindTexture(GL_TEXTURE_2D, textures[i]);
  }
  glActiveTexture(GL_TEXTURE0);
  if (!scene) return;
  // World = M * clip + offset; the shader projects, so invert M.
  const float *m = sCapturedScene.worldFromClip;
  const double det = m[0] * ((double)m[4] * m[8] - (double)m[5] * m[7]) - m[1] * ((double)m[3] * m[8] - (double)m[5] * m[6])
      + m[2] * ((double)m[3] * m[7] - (double)m[4] * m[6]);
  float inverse[9];
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) {
      const int a = (j + 1) % 3, b = (j + 2) % 3, c = (i + 1) % 3, d = (i + 2) % 3;
      inverse[i * 3 + j] = (float)(((double)m[a * 3 + c] * m[b * 3 + d] - (double)m[a * 3 + d] * m[b * 3 + c]) / det);
    }
  glProgramUniformMatrix3fv(program, location("sceneFromWorld"), 1, GL_TRUE, inverse);
  glProgramUniform3fv(program, location("sceneOffset"), 1, sCapturedScene.offset);
  const GLint *view = sCapturedScene.viewport;
  glProgramUniform4f(program, location("sceneView"), (float)view[0] / s_MaxViewWidth, (float)view[1] / SIM_NDS_SCREEN_HEIGHT,
      (float)view[2] / s_MaxViewWidth, (float)view[3] / SIM_NDS_SCREEN_HEIGHT);
  glProgramUniform4f(program, location("sceneRange"), sCapturedScene.wBuffer ? 1 : 0, rain->depth[0], rain->depth[1], rain->depth[2]);
}
void SIM_SetFieldMist(float r, float g, float b, float strength, float base, float depth) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  glProgramUniform4f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "groundMist"), r, g, b, strength);
  glProgramUniform2f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "groundMistLayer"), base, depth);
}
void SIM_SetFieldCanopy(const float light[3], const float shade[3], float strength, float slantX, float slantZ) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  glProgramUniform4f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "canopyLight"), light[0], light[1], light[2], strength);
  glProgramUniform3f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "canopyShade"), shade[0], shade[1], shade[2]);
  glProgramUniform2f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "canopySlant"), slantX, slantZ);
}
// The same cells and hash as CanopyLight in g3_fragment.glsl.
BOOL SIM_CanopyPool(int cellX, int cellZ, float *x, float *z, float *radius) {
  u32 h = (u32)(cellX + 91) * 1597334677u ^ (u32)(cellZ + 37) * 3812015801u;
  h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
  if ((h & 7) >= 5)
    return FALSE;
  *x = (cellX + 0.5f) * SIM_CANOPY_CELL + (((h >> 3) & 31) / 31.0f - 0.5f) * 36;
  *z = (cellZ + 0.5f) * SIM_CANOPY_CELL + (((h >> 8) & 31) / 31.0f - 0.5f) * 36;
  *radius = 24 + ((h >> 13) & 15) * 1.4f;
  return *radius >= 31;
}
void SIM_SetFieldSurface(BOOL surface) { G3SIM_SetFieldSurface(surface ? 1 : 0); }

void SIM_SetFieldAtmosphere(float fogR, float fogG, float fogB, float strength, float start, float end) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  glProgramUniform4f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "atmosphereFog"), fogR, fogG, fogB, strength);
  glProgramUniform2f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "atmosphereRange"), start, end);
}

// The arena's detail textures keep their own texture units, past the ones the
// 2D compositor leaves its layers bound to.
static constexpr GLint s_ArenaTexUnit = 17;
static GLuint sArenaTextures[SIM_ARENA_TEXTURES];
static float sArenaMeans[SIM_ARENA_TEXTURES][3];
void SIM_SetArenaTexture(int slot, const u8 *rgba, int width, int height) {
  if (slot < 0 || slot >= SIM_ARENA_TEXTURES) return;
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  if (sArenaTextures[slot]) {
    glDeleteTextures(1, &sArenaTextures[slot]);
    sArenaTextures[slot] = 0;
  }
  glActiveTexture(GL_TEXTURE0 + s_ArenaTexUnit + slot);
  if (rgba != nullptr && width > 0 && height > 0) {
    glGenTextures(1, &sArenaTextures[slot]);
    glBindTexture(GL_TEXTURE_2D, sArenaTextures[slot]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (slot == 2) {
      // Unfiltered panorama and cutouts are read with texelFetch.
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    } else {
      // The shader adds a texel's difference from the texture's mean color.
      double sum[3] = {};
      for (int i = 0; i < width * height; i++)
        for (int c = 0; c < 3; c++) sum[c] += rgba[i * 4 + c];
      for (int c = 0; c < 3; c++) sArenaMeans[slot][c] = (float)(sum[c] / (255.0 * width * height));
      glGenerateMipmap(GL_TEXTURE_2D);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
      // The ground is seen at a shallow angle, where plain mipmaps blur it.
      if (GLAD_GL_EXT_texture_filter_anisotropic || GLAD_GL_ARB_texture_filter_anisotropic) {
        GLfloat most = 1;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &most);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, most < 16 ? most : 16);
      }
    }
  } else {
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  glActiveTexture(GL_TEXTURE0);
}
void SIM_SetArena(const SIMArena *arena) {
  G3SIM_FlushArray();
  G3SIM_DrawItems();
  const GLuint program = g3shaderProgramID;
  float values[8][4] = {
    { arena->time, arena->wind[0], arena->wind[1], arena->wind[2] },
    { arena->ground[0], arena->ground[1], arena->ground[2], arena->ground[3] },
    { arena->sky[0], arena->sky[1], arena->sky[2], arena->sky[3] },
    { arena->platforms[0][0], arena->platforms[0][1], arena->platforms[0][2], arena->platforms[0][3] },
    { arena->platforms[1][0], arena->platforms[1][1], arena->platforms[1][2], arena->platforms[1][3] },
    { arena->platform[0], arena->platform[1], arena->platform[2], arena->platform[3] },
    { arena->grass[0], arena->grass[1], arena->grass[2], arena->grass[3] },
    { arena->mirror[0], arena->mirror[1], arena->mirror[2], arena->mirror[3] },
  };
  // Without its texture a detail falls back to the model's colors.
  if (!sArenaTextures[0] && values[1][0] != static_cast<float>(SIM_ARENA_GROUND_WATER)) values[1][0] = SIM_ARENA_GROUND_PLAIN;
  if (!sArenaTextures[1]) values[5][0] = 0;
  G3SIM_BeginArenaGround(sFieldWorldFromClip, sFieldWorldOffset);
  glProgramUniform4fv(program, glGetUniformLocation(program, "arena"), 8, &values[0][0]);
  glProgramUniform2fv(program, glGetUniformLocation(program, "arenaDepth"), 1, arena->depth);
  glProgramUniform3fv(program, glGetUniformLocation(program, "arenaScenery"), 1, arena->scenery);
  glProgramUniform3fv(program, glGetUniformLocation(program, "arenaMean"), 2, &sArenaMeans[0][0]);
  float shadows[SIM_ARENA_SHADOWS * 2][4] = {};
  int shadowCount = arena->shadowCount < 0 ? 0 : arena->shadowCount > SIM_ARENA_SHADOWS ? SIM_ARENA_SHADOWS : arena->shadowCount;
  for (int i = 0; i < shadowCount; i++) {
    const float *shadow = arena->shadows[i];
    shadows[i * 2][0] = shadow[0];
    shadows[i * 2][1] = shadow[1];
    shadows[i * 2][2] = shadow[2];
    shadows[i * 2][3] = shadow[3];
    shadows[i * 2 + 1][0] = 1.0f / (shadow[4] > 0.01f ? shadow[4] : 0.01f);
    shadows[i * 2 + 1][1] = 1.0f / (shadow[5] > 0.01f ? shadow[5] : 0.01f);
    shadows[i * 2 + 1][2] = shadow[6];
  }
  glProgramUniform4fv(program, glGetUniformLocation(program, "arenaShadow"), SIM_ARENA_SHADOWS * 2, &shadows[0][0]);
  glProgramUniform1i(program, glGetUniformLocation(program, "arenaShadowCount"), shadowCount);
  for (int slot = 0; slot < SIM_ARENA_TEXTURES; slot++) {
    char name[32];
    snprintf(name, sizeof(name), "arenaTexture%d", slot);
    glProgramUniform1i(program, glGetUniformLocation(program, name), s_ArenaTexUnit + slot);
    glActiveTexture(GL_TEXTURE0 + s_ArenaTexUnit + slot);
    glBindTexture(GL_TEXTURE_2D, sArenaTextures[slot]);
  }
  glActiveTexture(GL_TEXTURE0);
}
BOOL SIM_GetArenaGroundCoord(float x, float z, float *s, float *t) {
  return G3SIM_GetArenaGroundCoord(x, z, s, t);
}


// Shaders
static GLint g2VertexShader;
static GLint g2FragmentShader;
static GLint myVertexShader;
static GLint myFragmentShader;

// GL Context
static SDL_GLContext context;

static SDL_Window *window;

u8 s_SIM_dbg_dumpSound = 0;
u8 s_SIM_dbg_soundSoloChannel = 0xFF;
void *win_snd_channel_bufs[32] = {0};
WIN_snd_channel_info win_snd_channels[32];
WIN_snd_channel_info win_sndi_channels[16] = {0};
WIN_snd_alarm_info win_snd_alarms[32] = {0};
SNDSharedWork *win_SNDi_SharedWork;

OSIrqFunction OS_IRQTable[OS_IRQ_TABLE_MAX] = {
    OS_IrqDummy, // VBlank (for ARM9)
    OS_IrqDummy, // HBlank
    OS_IrqDummy, // VCounter
    OS_IrqDummy, // timer0
    OS_IrqDummy, // timer1
    OS_IrqDummy, // timer2
    OS_IrqDummy, // timer3
    OS_IrqDummy, // serial communication (will not occur)
    OS_IrqDummy, // DMA0
    OS_IrqDummy, // DMA1
    OS_IrqDummy, // DMA2
    OS_IrqDummy, // DMA3
    OS_IrqDummy, // key
    OS_IrqDummy, // cartridge
    OS_IrqDummy, // (not used)
    OS_IrqDummy, // (not used)
    OS_IrqDummy, // sub processor
    OS_IrqDummy, // sub processor send FIFO empty
    OS_IrqDummy, // sub processor receive FIFO not empty
    OS_IrqDummy, // card data transfer finish
    OS_IrqDummy, // card IREQ
    OS_IrqDummy, // geometry command FIFO
    OS_IrqDummy, // Power Management IC
    OS_IrqDummy, // SPI data transfer
    OS_IrqDummy  // Wireless module
};

u8 s_mosaicTable[16][256];

static u8 isMouseDown = 0;
static SIM::Input::TouchCursor sTouchCursor;
static SDL_GameController *sTouchController;
static bool sCursorRequested;

BOOL SIM_ReadTouchCursor(int *x, int *y, BOOL *down) {
  if (s_SIM_config.screenLayout != SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY ||
      !sTouchCursor.active || SIM::GUI::IsEnabled()) return FALSE;
  sCursorRequested = true;
  *x = (int)sTouchCursor.x;
  *y = (int)sTouchCursor.y;
  *down = sTouchCursor.down;
  return TRUE;
}

static void DrawTouchCursor(int w, int h) {
  const bool single = s_SIM_config.screenLayout == SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY;
  const bool visible = !single || sCursorRequested;
  sCursorRequested = false;
  if (!visible || !sTouchCursor.active || SIM::GUI::IsEnabled()) return;

  const int width = single ? SDL_min(w, h * 4 / 3) : (int)(s_TouchPanelCoords[2] - s_TouchPanelCoords[0]);
  const int height = single ? SDL_min(h, w * 3 / 4) : (int)(s_TouchPanelCoords[3] - s_TouchPanelCoords[1]);
  const int left = single ? (w - width) / 2 : (int)s_TouchPanelCoords[0];
  const int top = single ? (h - height) / 2 : (int)s_TouchPanelCoords[1];
  const ImVec2 center(left + ((int)sTouchCursor.x + .5f) * width / 256,
                      top + ((int)sTouchCursor.y + .5f) * height / 192);
  const float radius = SDL_clamp(height / 66.0f, 6.0f, 18.0f);
  const ImU32 color = sTouchCursor.down ? IM_COL32(255, 180, 62, 255) : IM_COL32(113, 231, 255, 255);
  auto *draw = ImGui::GetForegroundDrawList();
  draw->AddCircle(center, radius, IM_COL32(12, 19, 30, 240), 0, 4);
  draw->AddCircle(center, radius, color, 0, 2);
  draw->AddCircleFilled(center, sTouchCursor.down ? radius * .55f : 2.0f, color);
}

// Local Procedure Declarations
static u64 map(u64 x, u64 in_min, u64 in_max, u64 out_min, u64 out_max);
static void DrawScreenQuad();
static void DrawEngine(BOOL isSub);

static u8 s_numG3CommandsThisFrame = 0;

// Vcount stuff
static SDL_sem *vcountResetSemaphore;
static SDL_sem *vcountVblankSemaphore;

SDL_Joystick *s_SIM_SDLJoystick = NULL;

static void DrawScreenQuad() {
#ifdef SDK_TRACY_ENABLE
  TracyCZone(ctx, 1);
#endif
  glBindVertexArray(g2vertexArray);
  glBindBuffer(GL_ARRAY_BUFFER, g2vertexBuffer);
  G3SIM_Vertex_t *quadArray = sim_GetScreenQuadArray(s_SIM_config.screenLayout,
                                                     s_SIM_config.swapScreens);
  int arrayCount = sim_GetScreenQuadVertexCount(s_SIM_config.screenLayout,
                                                s_SIM_config.swapScreens);

  glBufferData(GL_ARRAY_BUFFER, sizeof(G3SIM_Vertex_t) * arrayCount, quadArray,
               GL_STATIC_DRAW);

  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(G3SIM_Vertex_t),
                        (void *)offsetof(G3SIM_Vertex_t, x));
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(G3SIM_Vertex_t),
                        (void *)offsetof(G3SIM_Vertex_t, s));

  glDrawArrays(GL_TRIANGLES, 0, arrayCount);
#ifdef SDK_TRACY_ENABLE
  TracyCZoneEnd(ctx);
#endif
}

SIM_config_type *SIM_GetConfigPtr() { return &s_SIM_config; }

SDL_Window * SIM_GetSDLWindow() {return window;}

static u64 map(u64 x, u64 in_min, u64 in_max, u64 out_min, u64 out_max) {
  return (x - in_min) * (out_max - out_min) / (in_max - in_min) + out_min;
}

void SIM_u16ToRGB(u16 in, u8 *r, u8 *g, u8 *b) {
  *r = ( (in & 0x1F) * 527 + 23 ) >> 6;
  *g = ( ((in >> 5) & 0x1F) * 527 + 23 ) >> 6;
  *b = ( ((in >> 10) & 0x1F) * 527 + 23 ) >> 6;
}

void *runVblankInterrupt(void *arg) {
  OS_IRQTable[OS_IE_V_BLANK - 1]();
  return NULL;
}

void GLAPIENTRY MessageCallback(GLenum source, GLenum type, GLuint id,
                                GLenum severity, GLsizei length,
                                const GLchar *message, const void *userParam) {
  // fprintf( stderr, "GL CALLBACK: %s type = 0x%x, severity = 0x%x, message =
  // %s\n",
  //          ( type == GL_DEBUG_TYPE_ERROR ? "** GL ERROR **" : "" ),
  //           type, severity, message );
}

static u32 sPendingInternalResolution;

void SIM_SetInternalResolutionAfterRender(int scale) {
  sPendingInternalResolution = scale < 1 ? 1 : (scale > 20 ? 20 : scale);
}

static void ApplyPendingInternalResolution() {
  if (!sPendingInternalResolution) return;
  const u32 scale = sPendingInternalResolution;
  sPendingInternalResolution = 0;
  if (scale == s_SIM_config.internalResolutionScale) return;
  GLint maxTextureSize, maxRenderbufferSize;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
  glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxRenderbufferSize);
  const u32 maxDimension = s_MaxViewWidth > SIM_NDS_SCREEN_HEIGHT ? s_MaxViewWidth : SIM_NDS_SCREEN_HEIGHT;
  if (maxDimension * scale > (u32)maxTextureSize ||
      maxDimension * scale > (u32)maxRenderbufferSize) return;
  GLint texture, renderbuffer, activeTexture;
  glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
  for (GLuint id : {g3RenderTextureId, g3FogTextureId, g3EmissionTextureId}) {
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s_MaxViewWidth * scale,
                 SIM_NDS_SCREEN_HEIGHT * scale, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  }
  glBindRenderbuffer(GL_RENDERBUFFER, g3RenderBufferId);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8,
      s_MaxViewWidth * scale, SIM_NDS_SCREEN_HEIGHT * scale);
  // New storage has undefined contents; initialize every color attachment and
  // the depth/stencil buffer before the game starts the next 3D frame.
  GLint framebuffer, stencilMask;
  GLboolean depthMask;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
  glGetIntegerv(GL_STENCIL_WRITEMASK, &stencilMask);
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
  const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g3FrameBuffer);
  const GLfloat clearColor[] = {0, 0, 0, 0};
  for (int i = 0; i < 3; i++) glClearBufferfv(GL_COLOR, i, clearColor);
  glDepthMask(GL_TRUE);
  glStencilMask(0xff);
  glClearBufferfi(GL_DEPTH_STENCIL, 0, 1.0f, 0);
  glDepthMask(depthMask);
  glStencilMask(stencilMask);
  if (scissor) glEnable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
  glBindTexture(GL_TEXTURE_2D, texture);
  glBindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
  glActiveTexture(activeTexture);
  sBloom.Resize(s_MaxViewWidth, SIM_NDS_SCREEN_HEIGHT * 2, scale);
  s_SIM_config.internalResolutionScale = scale;
  SIM_Config_SaveConfigFile(&s_SIM_config);
}

static void ApplyPending3DAntialiasing(bool resolutionChanged) {
  if (!resolutionChanged && sAntialiasRequested == sAntialiasApplied) return;
  s3DTarget.Resize(s_MaxViewWidth * s_SIM_config.internalResolutionScale,
      SIM_NDS_SCREEN_HEIGHT * s_SIM_config.internalResolutionScale, sAntialiasRequested);
  sAntialiasApplied = sAntialiasRequested;
}

void *SIM_RenderInit(void *arg) {

#ifdef SDL_HINT_WINDOWS_DPI_AWARENESS
  SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
  SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER |
           SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER);
  SIM_Audio_Init(44100);

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetSwapInterval(s_SIM_config.vsyncInterval);

  u32 windowHeight;
  u32 windowWidth;

  bool isSteamDeck = false;

  #ifdef SDK_BUILD_LINUX
  char * steamDeckEnv = getenv("SteamDeck");
  if(steamDeckEnv && (strcmp(steamDeckEnv, "1") == 0)) {
    isSteamDeck = true;
  }
  #endif

  if ((s_SIM_config.windowWidth == 0 || s_SIM_config.windowHeight == 0) ) {
    if(isSteamDeck) {
      windowHeight = SteamDeckHeight;
      windowWidth = SteamDeckWidth;
    } else {
      switch (s_SIM_config.screenLayout) {
      default:
      case SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY:
        windowHeight = 576;
        windowWidth = 1024;
        break;
      case SIM_CONFIG_SCREEN_LAYOUT_VERTICAL:
        windowHeight = SIM_NDS_SCREEN_HEIGHT * 2 * 2;
        windowWidth = SIM_NDS_SCREEN_WIDTH * 2;
        break;
      case SIM_CONFIG_SCREEN_LAYOUT_HORIZONTAL:
        windowHeight = SIM_NDS_SCREEN_HEIGHT * 2;
        windowWidth = SIM_NDS_SCREEN_WIDTH * 2 * 2;
        break;
      case SIM_CONFIG_SCREEN_LAYOUT_LARGE:
        windowHeight = SIM_NDS_SCREEN_HEIGHT * 2 * 2;
        windowWidth = (SIM_NDS_SCREEN_WIDTH * 2 * 2) + (SIM_NDS_SCREEN_WIDTH * 2);
        break;
      }
    }
  } else {
    windowHeight = s_SIM_config.windowHeight;
    windowWidth = s_SIM_config.windowWidth;
  }

  std::string windowTitle = "libntr Application";

  CARDRomHeader *cardHeader = (CARDRomHeader *)(HW_ROM_HEADER_BUF);

  if (strlen(cardHeader->game_name) > 0) {
    char gameName[13] = {0};
    char gameCode[5] = {0};
    char makerCode[3] = {0};

    strncpy(gameName, cardHeader->game_name, 12);
    strncpy(gameCode, (char *)&cardHeader->game_code, 4);
    strncpy(makerCode, (char *)&cardHeader->maker_code, 2);

    windowTitle = std::string(gameName) + " [" + std::string(gameCode) +
                  std::string(makerCode) + "]";
  }

  window = SDL_CreateWindow(
      windowTitle.c_str(), 100, 100, windowWidth, windowHeight,
      SDL_WINDOW_SHOWN | SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
  context = SDL_GL_CreateContext(window);

  if(s_SIM_config.fullScreen) {
    SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);
  }

  gladLoadGLLoader(SDL_GL_GetProcAddress);

  glViewport(0, 0, windowWidth, windowHeight);

  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);

  glEnable(GL_DEBUG_OUTPUT);
  glDebugMessageCallback(MessageCallback, 0);

  GLint status;
  GLint logSize = 0;

  GLchar *errorBuf;

  glGenTextures(4, s_bgTextureId);
  glActiveTexture(GL_TEXTURE0);

  for (int i = 0; i < 4; i++) {
    glActiveTexture(GL_TEXTURE0 + s_bgTexUnits[i]);
    glBindTexture(GL_TEXTURE_2D, s_bgTextureId[i]);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIM_NDS_SCREEN_WIDTH,
                 SIM_NDS_SCREEN_HEIGHT * 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  }

  glGenTextures(1, &s_TrainerBannerTexture);
  glBindTexture(GL_TEXTURE_2D, s_TrainerBannerTexture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, SIM_NDS_SCREEN_HEIGHT * 2,
               0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

  glGenTextures(4, s_WideBgTexture);
  for (int i = 0; i < 4; i++) {
    glBindTexture(GL_TEXTURE_2D, s_WideBgTexture[i]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, SIM_NDS_SCREEN_HEIGHT * 2,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  }

  {
    GLint units = 0;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
    s_SmoothBgAvailable = units > s_SmoothBgTexUnit;
  }
  glGenTextures(1, &s_SmoothBgTexture);
  glActiveTexture(GL_TEXTURE0 + (s_SmoothBgAvailable ? s_SmoothBgTexUnit : 0));
  glBindTexture(GL_TEXTURE_2D, s_SmoothBgTexture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  {
    const float zero = 0.0f;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, 1, 1, 0, GL_RED, GL_FLOAT, &zero);
  }

  glGenTextures(1, &s_FieldParticlesTexture);
  glActiveTexture(GL_TEXTURE0 + s_FieldParticlesTexUnit);
  glBindTexture(GL_TEXTURE_2D_ARRAY, s_FieldParticlesTexture);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
  glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, SIM_FIELD_SPRITE_WIDTH,
              SIM_NDS_SCREEN_HEIGHT * 2, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

  glGenTextures(5, s_objTextureId);
  glActiveTexture(GL_TEXTURE0);

  for (int i = 0; i < 5; i++) {
    glActiveTexture(GL_TEXTURE0 + s_objTexUnits[i]);
    glBindTexture(GL_TEXTURE_2D, s_objTextureId[i]);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIM_NDS_SCREEN_WIDTH,
                 SIM_NDS_SCREEN_HEIGHT * 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  }

#define GenerateTexture(_id, _width, _height)                                  \
  glGenTextures(1, &_id);                                                      \
  glActiveTexture(GL_TEXTURE0);                                                \
  glBindTexture(GL_TEXTURE_2D, _id);                                           \
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);           \
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);           \
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);                \
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);                \
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, _width, _height, 0, GL_RGBA,        \
               GL_UNSIGNED_BYTE, NULL);

#define CompileShaderCommon(_id, _source)                                      \
  glShaderSource(_id, 1, &_source, NULL);                                      \
  glCompileShader(_id);                                                        \
  glGetShaderiv(_id, GL_COMPILE_STATUS, &status);                              \
  if (status != GL_TRUE) {                                                     \
    glGetShaderiv(g2FragmentShader, GL_INFO_LOG_LENGTH, &logSize);             \
    errorBuf = static_cast<GLchar *>(malloc(logSize * sizeof(GLchar)));        \
    glGetShaderInfoLog(_id, logSize, &logSize, (GLchar *)errorBuf);            \
    printf("ERROR COMPILING _source SHADER:\n%s\n", errorBuf);                 \
    free(errorBuf);                                                            \
  }

#define CompileVertexShader(_id, _source)                                      \
  _id = glCreateShader(GL_VERTEX_SHADER);                                      \
  CompileShaderCommon(_id, _source);

#define CompileFragmentShader(_id, _source)                                    \
  _id = glCreateShader(GL_FRAGMENT_SHADER);                                    \
  CompileShaderCommon(_id, _source);

#define LinkShader(_id, _vertex, _fragment)                                    \
  glAttachShader(_id, _vertex);                                                \
  glAttachShader(_id, _fragment);                                              \
  glLinkProgram(_id);                                                          \
  glGetError();                                                                \
  glGetProgramiv(_id, GL_LINK_STATUS, &status);                                \
  if (status != GL_TRUE) {                                                     \
    glGetProgramiv(_id, GL_INFO_LOG_LENGTH, &logSize);                         \
    errorBuf = (GLchar *)malloc(logSize * sizeof(GLchar));                     \
    glGetProgramInfoLog(_id, logSize, &logSize, (GLchar *)errorBuf);           \
    glGetError();                                                              \
    printf("ERROR LINKING _id SHADER:\n%s\n", errorBuf);                       \
    free(errorBuf);                                                            \
  }                                                                            \
  glValidateProgram(_id);                                                      \
  glUseProgram(_id);

  GenerateTexture(dummyScreenTextureId, SIM_NDS_SCREEN_WIDTH,
                  SIM_NDS_SCREEN_HEIGHT * 2);
  GenerateTexture(objWindowTextureId, SIM_NDS_SCREEN_WIDTH,
                  SIM_NDS_SCREEN_HEIGHT * 2);

  // Only the main engine draws 3D. Screen placement happens in the compositor.
  glGenFramebuffers(1, &g3FrameBuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, g3FrameBuffer);
  glGenTextures(1, &g3RenderTextureId);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, g3RenderTextureId);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
               s_MaxViewWidth * s_SIM_config.internalResolutionScale,
               SIM_NDS_SCREEN_HEIGHT * s_SIM_config.internalResolutionScale,
               0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
  // The rows beyond the screen used to sample the empty half of the texture.
#ifdef SDK_BUILD_NX
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#else
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
#endif
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         g3RenderTextureId, 0);
  // Keep each pixel's fog state separate from the blended scene color.
  glGenTextures(1, &g3FogTextureId);
  glBindTexture(GL_TEXTURE_2D, g3FogTextureId);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
               s_MaxViewWidth * s_SIM_config.internalResolutionScale,
               SIM_NDS_SCREEN_HEIGHT * s_SIM_config.internalResolutionScale,
               0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D,
                         g3FogTextureId, 0);
  // Emitted light, filtered because the bloom prefilter averages it.
  glGenTextures(1, &g3EmissionTextureId);
  glBindTexture(GL_TEXTURE_2D, g3EmissionTextureId);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
               s_MaxViewWidth * s_SIM_config.internalResolutionScale,
               SIM_NDS_SCREEN_HEIGHT * s_SIM_config.internalResolutionScale,
               0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D,
                         g3EmissionTextureId, 0);
  const GLenum g3DrawBuffers[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2};
  glDrawBuffers(3, g3DrawBuffers);
  glGenRenderbuffers(1, &g3RenderBufferId);
  glBindRenderbuffer(GL_RENDERBUFFER, g3RenderBufferId);
  glRenderbufferStorage(
      GL_RENDERBUFFER, GL_DEPTH24_STENCIL8,
      s_MaxViewWidth * s_SIM_config.internalResolutionScale,
      SIM_NDS_SCREEN_HEIGHT * s_SIM_config.internalResolutionScale);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                            GL_RENDERBUFFER, g3RenderBufferId);

  glStencilMask(0xff);
  glClearStencil(0);
  glClear(GL_STENCIL_BUFFER_BIT);

  // Check FBO status
  int fboStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (fboStatus != GL_FRAMEBUFFER_COMPLETE) {
    printf("Framebuffer error: %d\n", fboStatus);
  }

  // Unbind all that stuff
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindRenderbuffer(GL_RENDERBUFFER, 0);

  glBindTexture(GL_TEXTURE_2D, g2TextureId);

  glGenFramebuffers(1, &g2FrameBuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);

  // Reduce a composed screen to a single color entirely on the GPU. A square,
  // power-of-two target gives every part of the screen equal weight in mipmaps.
  glGenTextures(1, &s_SideAverageTexture);
  glActiveTexture(GL_TEXTURE0 + s_SideAverageTexUnit);
  glBindTexture(GL_TEXTURE_2D, s_SideAverageTexture);
  glTexStorage2D(GL_TEXTURE_2D, 9, GL_RGBA16F, 256, 256);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glGenFramebuffers(1, &s_SideAverageFramebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, s_SideAverageFramebuffer);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         s_SideAverageTexture, 0);
  s_SideAverageReady = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  if (!s_SideAverageReady) {
    printf("Side gradient framebuffer unavailable; using backdrop color.\n");
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
  glActiveTexture(GL_TEXTURE0);

  // SIM_HoldMainScreen's snapshot, sized to the drawable on capture. It needs a
  // 17th fragment sampler; without one, holds cut straight to the live screen.
  {
    GLint units = 0;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
    s_HeldScreenAvailable = units > s_HeldScreenTexUnit;
    glGenTextures(1, &s_HeldScreenTexture);
    glActiveTexture(GL_TEXTURE0 + (s_HeldScreenAvailable ? s_HeldScreenTexUnit : 0));
    glBindTexture(GL_TEXTURE_2D, s_HeldScreenTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    if (!s_HeldScreenAvailable) glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
    glActiveTexture(GL_TEXTURE0);
  }

  // Per-scanline windows and color effects shared by every layer.
  glGenTextures(1, &s_WindowMaskTexture);
  glActiveTexture(GL_TEXTURE0 + s_WindowMaskTexUnit);
  glBindTexture(GL_TEXTURE_2D, s_WindowMaskTexture);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_RG8UI, SIM_FIELD_SPRITE_WIDTH, SIM_NDS_SCREEN_HEIGHT * 2);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glGenTextures(1, &s_ScanlineBlendTexture);
  glActiveTexture(GL_TEXTURE0 + s_ScanlineBlendTexUnit);
  glBindTexture(GL_TEXTURE_2D, s_ScanlineBlendTexture);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16UI, 1, SIM_NDS_SCREEN_HEIGHT * 2);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glActiveTexture(GL_TEXTURE0);

  // Setup G3 Shader Program
  g3shaderProgramID = glCreateProgram();
  CompileVertexShader(myVertexShader, SIM::G3VertexShader);
  CompileFragmentShader(myFragmentShader, SIM::G3FragmentShader);
  LinkShader(g3shaderProgramID, myVertexShader, myFragmentShader);
  ResetFieldGrade();
  glProgramUniform1f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "fieldEmissionWeight"), 1);

  // Setup G2 Shader Program
  g2shaderProgramID = glCreateProgram();
  CompileVertexShader(g2VertexShader, SIM::G2VertexShader);
  CompileFragmentShader(g2FragmentShader, SIM::G2FragmentShader);
  LinkShader(g2shaderProgramID, g2VertexShader, g2FragmentShader);

  sFieldCoverage.Init(SIM::BloomVertexShader, SIM::FieldCoverageFragmentShader, s_MaxViewWidth, SIM_NDS_SCREEN_HEIGHT);
  sBloom.Init(SIM::BloomVertexShader, SIM::BloomFragmentShader);
  sBloom.Resize(s_MaxViewWidth, SIM_NDS_SCREEN_HEIGHT * 2, s_SIM_config.internalResolutionScale);
  glUseProgram(g2shaderProgramID);

  GLint texUnitLoc = glGetUniformLocation(g2shaderProgramID, "myTexture");
  glProgramUniform1i(g2shaderProgramID, texUnitLoc, 0);

  // Set up the texture units in the shader
  glUniform1iv(glGetUniformLocation(g2shaderProgramID, "bgTexture"), 4,
               s_bgTexUnits);
  glUniform1iv(glGetUniformLocation(g2shaderProgramID, "objTexture"), 5,
               s_objTexUnits);

  glGenVertexArrays(1, &g2vertexArray);
  glBindVertexArray(g2vertexArray);
  glGenBuffers(1, &g2vertexBuffer);

  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                      GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

  SDL_GL_SwapWindow(window);

  // Setup ImGui
  SIM::GUI::Init(window, context);

  clock_gettime(CLOCK_MONOTONIC, &s_SIM_lastFrameEnd);

  return nullptr;
}

// SIM_HoldMainScreen's weight for this frame's main screen: 1 while held, then
// falling over the release's frames.
static float HeldScreenWeight() {
  if (s_ReleaseRequested.exchange(false)) {
    s_HoldRequested = false;
    s_HeldFadeLeft = s_HoldCaptured.exchange(false) ? s_ReleaseFrames.load() : 0;
    s_HeldFadeFrames = s_HeldFadeLeft;
  }
  if (!s_HeldScreenAvailable || s_DrawableSize[0] != s_HeldScreenSize[0] ||
      s_DrawableSize[1] != s_HeldScreenSize[1]) {
    s_HeldFadeLeft = 0;
    return 0.0f;
  }
  if (s_HoldCaptured) return 1.0f;
  if (s_HeldFadeLeft == 0) return 0.0f;
  return (float)s_HeldFadeLeft-- / (float)(s_HeldFadeFrames + 1);
}

// Copies the frame drawn so far (the main screen, before the GUI) once a hold asks.
static void CaptureHeldScreen() {
  if (!s_HoldRequested) return;
  if (s_HeldScreenAvailable && s_DrawableSize[0] > 0 && s_DrawableSize[1] > 0) {
    GLint activeTexture;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
    glActiveTexture(GL_TEXTURE0 + s_HeldScreenTexUnit);
    glBindTexture(GL_TEXTURE_2D, s_HeldScreenTexture);
    if (s_HeldScreenSize[0] != s_DrawableSize[0] || s_HeldScreenSize[1] != s_DrawableSize[1]) {
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s_DrawableSize[0], s_DrawableSize[1], 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, NULL);
      s_HeldScreenSize[0] = s_DrawableSize[0];
      s_HeldScreenSize[1] = s_DrawableSize[1];
    }
    GLint readFramebuffer;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, s_DrawableSize[0], s_DrawableSize[1]);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readFramebuffer);
    glActiveTexture(activeTexture);
  }
  s_HeldFadeLeft = 0;
  s_HoldRequested = false;
  s_HoldCaptured = true;
}

static void DrawEngine(BOOL isSub) {
#ifdef SDK_TRACY_ENABLE
  const char *zoneName = isSub ? "DrawEngine (SUB)" : "DrawEngine (MAIN)";
  TracyCZone(ctx, 1);
  TracyCZoneName(ctx, zoneName, strlen(zoneName));
#endif
  u8 bg0as3d;
  u8 maxPriority;
  u8 maxPriorityBG;
  u8 bgEnabled[4];
  u8 bgMode;
  GLint bgOrder[4];
  GLint bgPriorities[4];

  u32 dispSel = s_reg_GX_POWCNT >> 15;
  const bool singleScreen = s_SIM_config.screenLayout == SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY;
  if (singleScreen && !(dispSel ? !isSub : isSub)) {
    return;
  }
  const u32 menuBackgroundLayers = singleScreen && s_MenuBackground.isSub == isSub
      ? s_MenuBackground.layers : 0;
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "menuBackgroundLayers"),
                     menuBackgroundLayers);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "menuBackgroundMode"),
                     s_MenuBackground.mode);

  // Get the enabled BGs
  u32 dispcnt = isSub ? s_reg_GXS_DB_DISPCNT : s_reg_GX_DISPCNT;
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "dispcnt"), dispcnt);

  bgEnabled[0] = (dispcnt >> 8) & 0x01;
  bg0as3d = !isSub && ((dispcnt >> 3) & 0x01);
  bgEnabled[1] = (dispcnt >> 8) & 0x02;
  bgEnabled[2] = (dispcnt >> 8) & 0x04;
  bgEnabled[3] = (dispcnt >> 8) & 0x08;

  // Get the graphics mode
  bgMode = (u8)(dispcnt & 0x7);

  // Get the backdrop color
  u8 backdropR;
  u8 backdropG;
  u8 backdropB;
  u16 backdropColor;
  backdropColor =
      isSub ? *(u16 *)&s_HW_DB_BG_PLTT[0] : *(u16 *)&s_HW_BG_PLTT[0];
  SIM_u16ToRGB(backdropColor, &backdropR, &backdropG, &backdropB);
  glProgramUniform4f(g2shaderProgramID,
                     glGetUniformLocation(g2shaderProgramID, "backdropColor"),
                     (float)backdropR / 255.0f, (float)backdropG / 255.0f,
                     (float)backdropB / 255.0f, 1.0f);

  // Get the BG priorities
  u16 bg0cnt = isSub ? s_reg_G2S_DB_BG0CNT : s_reg_G2_BG0CNT;
  u16 bg1cnt = isSub ? s_reg_G2S_DB_BG1CNT : s_reg_G2_BG1CNT;
  u16 bg2cnt = isSub ? s_reg_G2S_DB_BG2CNT : s_reg_G2_BG2CNT;
  u16 bg3cnt = isSub ? s_reg_G2S_DB_BG3CNT : s_reg_G2_BG3CNT;

  bgPriorities[0] = bg0cnt & (u16)3;
  bgPriorities[1] = bg1cnt & (u16)3;
  bgPriorities[2] = bg2cnt & (u16)3;
  bgPriorities[3] = bg3cnt & (u16)3;


  // Determine the order to draw the BGs
  bgOrder[0] = 0;
  bgOrder[1] = 1;
  bgOrder[2] = 2;
  bgOrder[3] = 3;

  for (int i = 0; i < 4; i++) {
    maxPriorityBG = 0;
    maxPriority = 0;
    for (int j = 0; j < 4; j++) {
      if (bgPriorities[j] == 0xFF) {
        continue;
      }
      if (bgPriorities[j] >= maxPriority) {
        maxPriorityBG = j;
        maxPriority = bgPriorities[j];
      }
    }
    bgOrder[i] = maxPriorityBG;
    bgPriorities[maxPriorityBG] = 0xFF;
  }


  // Clear out the textures
  for (int i = 0; i < 4; i++) {
    glActiveTexture(GL_TEXTURE0 + s_bgTexUnits[0]);
    glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
  }

  for (int i = 0; i < 5; i++) {
    glActiveTexture(GL_TEXTURE0 + s_objTexUnits[0]);
    glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
  }

  const u32 objPriorities = G2SIM_ObjPriorities(isSub);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "objPriorities"), objPriorities);
  u8 *const mainObj[] = {oam0Tex, oam1Tex, oam2Tex, oam3Tex};
  u8 *const subObj[] = {oam0sTex, oam1sTex, oam2sTex, oam3sTex};
  u8 *const *obj = isSub ? subObj : mainObj;
  u8 *objWindowBuf = isSub ? objWindowsTex : objWindowTex;
  memset(objWindowBuf, 0, sizeof(objWindowTex));
  for (int priority = 3; priority >= 0; priority--) {
    if (!(objPriorities & (1u << priority))) continue;
    u8 *pixelBuf = obj[priority];
    memset(pixelBuf, 0, sizeof(oam0Tex));
    for (int i = 0; i < SIM_NDS_SCREEN_HEIGHT; i++) {
      memset(OBJLine[isSub], 0, sizeof(OBJLine[isSub]));
      memset(OBJWindow[isSub], 0, sizeof(OBJWindow[isSub]));
      G2SIM_DrawOBJ(i, isSub, priority << 10, FALSE);
      u8 r;
      u8 g;
      u8 b;
      for (int j = 0; j < 256; j++) {
        if (OBJLine[isSub][j]) {
          u8 colorIdx = OBJLine[isSub][j] & 0xFF;
          if (colorIdx) {
            u16 *objPltt =
                isSub ? (u16 *)s_HW_DB_OBJ_PLTT
                      : (u16 *)((OBJLine[isSub][j] & OBJ_PIXEL_EXT_PLTT) ? HW_OBJ_PLTT_EXT : HW_OBJ_PLTT);
            u16 color = objPltt[colorIdx];
            SIM_u16ToRGB(color, &r, &g, &b);
            G2SIM_PlotPixel(pixelBuf, r, g, b, j, i, isSub);
          }
        }
        if (OBJWindow[isSub][j]) {
          G2SIM_PlotPixel(objWindowBuf, 255, 255, 255, j, i, isSub);
        }
      }
    }
  }

  // Keep the native OBJ composition intact. The extra texture contains only
  // registered field sprites rendered beyond native width, without clipping their edges.
  const bool fieldParticlesEnabled = !isSub && s_FieldViewWidth > SIM_NDS_SCREEN_WIDTH
                                     && G2SIM_HasFieldSprites();
  // A wide UI draws every main-engine sprite into the same wide texture, with
  // the palettes the native composition uses.
  const bool wideUI = !isSub && (s_reg_GX_POWCNT >> 15) && singleScreen && WideUIActive();
  if (wideUI) {
    glActiveTexture(GL_TEXTURE0 + s_FieldParticlesTexUnit);
    glBindTexture(GL_TEXTURE_2D_ARRAY, s_FieldParticlesTexture);
    G2SIM_SetWideObjAll(TRUE);
    for (int priority = 0; priority < 4; priority++) {
      if (!(objPriorities & (1u << priority))) continue;
      memset(s_FieldParticlesPixels, 0, sizeof(s_FieldParticlesPixels));
      for (int line = 0; line < SIM_NDS_SCREEN_HEIGHT; line++) {
        memset(s_FieldSpriteLine, 0, sizeof(u32) * SIM_FIELD_SPRITE_WIDTH);
        G2SIM_DrawOBJ(line, FALSE, priority << 10, TRUE);
        const int row = (s_reg_GX_POWCNT >> 15) ? 383 - line : 191 - line;
        for (int x = 0; x < SIM_FIELD_SPRITE_WIDTH; x++) {
          const u32 dot = s_FieldSpriteLine[x];
          const u8 index = dot & 0xFF;
          if (index) {
            const u16 *pltt = (u16 *)((dot & OBJ_PIXEL_EXT_PLTT) ? HW_OBJ_PLTT_EXT : HW_OBJ_PLTT);
            u8 *pixel = s_FieldParticlesPixels + 4 * (row * SIM_FIELD_SPRITE_WIDTH + x);
            SIM_u16ToRGB(pltt[index], &pixel[0], &pixel[1], &pixel[2]);
            pixel[3] = 255;
          }
        }
      }
      glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, priority,
                     SIM_FIELD_SPRITE_WIDTH, SIM_NDS_SCREEN_HEIGHT * 2, 1,
                     GL_RGBA, GL_UNSIGNED_BYTE, s_FieldParticlesPixels);
    }
    G2SIM_SetWideObjAll(FALSE);
  } else if (fieldParticlesEnabled) {
    glActiveTexture(GL_TEXTURE0 + s_FieldParticlesTexUnit);
    glBindTexture(GL_TEXTURE_2D_ARRAY, s_FieldParticlesTexture);
    const bool extendEdges = G2SIM_HasFieldSpriteEdges();
    const int nativeLeft = (SIM_FIELD_SPRITE_WIDTH - SIM_NDS_SCREEN_WIDTH) / 2;
    for (int priority = 0; priority < 4; priority++) {
      if (!(objPriorities & (1u << priority))) continue;
      memset(s_FieldParticlesPixels, 0, sizeof(s_FieldParticlesPixels));
      for (int line = 0; line < SIM_NDS_SCREEN_HEIGHT; line++) {
        memset(s_FieldSpriteLine, 0, sizeof(u32) * SIM_FIELD_SPRITE_WIDTH);
        G2SIM_DrawOBJ(line, FALSE, priority << 10, TRUE);
        for (int x = 0; x < SIM_FIELD_SPRITE_WIDTH; x++) {
          // Continue the league banner's 16-dot palette ramp, including its
          // moving jagged boundaries. Repeating raw strips would restart the
          // gradient every 32 dots and leave visible vertical joins.
          // Portraits and the VS logo are not registered in this buffer.
          int sampleX = x;
          if (extendEdges && x < nativeLeft) {
            sampleX = nativeLeft + ((x - nativeLeft) & 31);
          } else if (extendEdges && x >= nativeLeft + SIM_NDS_SCREEN_WIDTH) {
            sampleX = nativeLeft + SIM_NDS_SCREEN_WIDTH - 32 + ((x - nativeLeft) & 31);
          }
          u8 index = s_FieldSpriteLine[sampleX] & 0xFF;
          if (extendEdges && sampleX != x && (index & 15) >= 1 && (index & 15) <= 12) {
            // The two halves face opposite ways. Read the ramp direction from
            // two matching pattern phases instead of assuming either flip.
            const int stripLeft = x < nativeLeft ? nativeLeft : nativeLeft + SIM_NDS_SCREEN_WIDTH - 32;
            const int first = s_FieldSpriteLine[stripLeft] & 15;
            const int second = s_FieldSpriteLine[stripLeft + 16] & 15;
            if (first >= 1 && first <= 12 && second >= 1 && second <= 12) {
              const int step = second - first;
              int shade = ((index & 15) - 1 + step * ((x - sampleX) / 16)) % 12;
              if (shade < 0) shade += 12;
              index = (index & 0xF0) | (shade + 1);
            }
          }
          if (index) {
            u8 r, g, b;
            SIM_u16ToRGB(((u16 *)s_HW_OBJ_PLTT)[index], &r, &g, &b);
            const int row = (s_reg_GX_POWCNT >> 15) ? 383 - line : 191 - line;
            u8 *pixel = s_FieldParticlesPixels + 4 * (row * SIM_FIELD_SPRITE_WIDTH + x);
            pixel[0] = r; pixel[1] = g; pixel[2] = b; pixel[3] = 255;
          }
        }
      }
      glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, priority,
                     SIM_FIELD_SPRITE_WIDTH, SIM_NDS_SCREEN_HEIGHT * 2, 1,
                     GL_RGBA, GL_UNSIGNED_BYTE, s_FieldParticlesPixels);
    }
  }
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "fieldParticlesTexture"),
                     s_FieldParticlesTexUnit);

  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "fieldParticlesEnabled"),
                     fieldParticlesEnabled);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "wideUI"), wideUI);

  glProgramUniform4f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "vignette"),
                     s_Vignette.x, s_Vignette.y, s_Vignette.inner, s_Vignette.outer);
  glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "vignetteStrength"),
                     isSub ? 0.0f : s_Vignette.strength);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "vignetteKeepLayers"),
                     (int)s_Vignette.keepLayers);

  int smoothBgLayer = -1;
  {
    std::lock_guard<std::mutex> lock(s_SmoothBgMutex);
    if (wideUI && s_SmoothBgAvailable && s_SmoothBg.layer >= 0) {
      glActiveTexture(GL_TEXTURE0 + s_SmoothBgTexUnit);
      glBindTexture(GL_TEXTURE_2D, s_SmoothBgTexture);
      if (s_SmoothBg.dirty) {
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, s_SmoothBg.width, s_SmoothBg.height, 0,
                     GL_RED, GL_FLOAT, s_SmoothBg.field.data());
        s_SmoothBg.dirty = false;
      }
      float ramp[s_SmoothBgMaxEntries * 3];
      for (u32 i = 0; i < s_SmoothBg.numEntries; i++) {
        u8 r, g, b;
        SIM_u16ToRGB(((u16 *)s_HW_BG_PLTT)[s_SmoothBg.entries[i] & 0xFF], &r, &g, &b);
        ramp[i * 3 + 0] = r / 255.0f;
        ramp[i * 3 + 1] = g / 255.0f;
        ramp[i * 3 + 2] = b / 255.0f;
      }
      glProgramUniform3fv(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "smoothBgRamp"),
                          s_SmoothBg.numEntries, ramp);
      glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "smoothBgRampSize"),
                         s_SmoothBg.numEntries);
      smoothBgLayer = s_SmoothBg.layer;
    }
  }
  if (s_SmoothBgAvailable) {
    glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "smoothBgTexture"), s_SmoothBgTexUnit);
  }
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "smoothBgLayer"), smoothBgLayer);

  int wideBgMask = 0;

  // Draw the BGs
  for (int i = 0; i < 4; i++) {
    u8 curBgNum = bgOrder[i];

    if (curBgNum == 0 && bg0as3d) continue; // Bound directly to the 3D target below.
    if (bgEnabled[bgOrder[i]]) {
      G2SIM_DrawBG(bgOrder[i], bgMode, bg0as3d, isSub);
      if (wideUI && G2SIM_DrawBGWideHalf(curBgNum, bgMode, bg0as3d, s_WideBgHalf)) {
        u8 *const native[] = {bg0tex, bg1tex, bg2tex, bg3tex};
        glActiveTexture(GL_TEXTURE0 + s_bgTexUnits[curBgNum]);
        glBindTexture(GL_TEXTURE_2D, s_WideBgTexture[curBgNum]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, SIM_NDS_SCREEN_HEIGHT * 2,
                        GL_RGBA, GL_UNSIGNED_BYTE, native[curBgNum]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 256, 0, 256, SIM_NDS_SCREEN_HEIGHT * 2,
                        GL_RGBA, GL_UNSIGNED_BYTE, s_WideBgHalf);
        wideBgMask |= 1 << curBgNum;
      }
    } else {
      glActiveTexture(GL_TEXTURE0 + s_bgTexUnits[bgOrder[i]]);
      glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
    }
  }

  const bool wideTrainerBanner = !isSub && singleScreen && s_TrainerBannerWide
                                 && bgEnabled[3] && bgMode == 0;
  if (wideTrainerBanner) {
    glActiveTexture(GL_TEXTURE0 + s_bgTexUnits[3]);
    glBindTexture(GL_TEXTURE_2D, s_TrainerBannerTexture);
    G2SIM_DrawTrainerBannerWide();
  }
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "wideTrainerBanner"), wideTrainerBanner);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "wideBgMask"), wideBgMask);

  for (int i = 0; i < 4; i++) {
    if (!(objPriorities & (1u << i))) continue;
    glActiveTexture(GL_TEXTURE0 + s_objTexUnits[i]);
    glBindTexture(GL_TEXTURE_2D, s_objTextureId[i]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIM_NDS_SCREEN_WIDTH,
                    SIM_NDS_SCREEN_HEIGHT * 2, GL_RGBA, GL_UNSIGNED_BYTE, obj[i]);
  }

  glActiveTexture(GL_TEXTURE0 + s_bgTexUnits[0]);

  if (bgEnabled[0]) {
    if (bg0as3d) {
      glBindTexture(GL_TEXTURE_2D, sFieldCoverageApplied ? sFieldCoverage.Color() : g3RenderTextureId);
    } else {
      glBindTexture(GL_TEXTURE_2D, (wideBgMask & 1) ? s_WideBgTexture[0] : s_bgTextureId[0]);
    }
  } else {
    glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
  }

  glActiveTexture(GL_TEXTURE11);
  glBindTexture(GL_TEXTURE_2D, sFieldCoverageApplied ? sFieldCoverage.Fog() : g3FogTextureId);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "g3FogTexture"), 11);
  glActiveTexture(GL_TEXTURE0 + s_BloomTexUnit);
  glBindTexture(GL_TEXTURE_2D, sBloom.Texture());
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "bloomTexture"), s_BloomTexUnit);
  // Only the main engine composites the 3D layer.
  glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "bloomStrength"),
                     isSub ? 0.0f : sBloomApplied * SIMBloom::Normalization());
  glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "g3FogAlpha"),
                     (float)((s_reg_G3X_FOG_COLOR >> 16) & 31) / 32.0f);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "g3FogAlphaOnly"),
                     (s_reg_G3X_DISP3DCNT & (1 << 6)) != 0);

  // Setup the OBJWindow texture
  glActiveTexture(GL_TEXTURE0 + s_objWindowTexUnit);
  glBindTexture(GL_TEXTURE_2D, objWindowTextureId);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIM_NDS_SCREEN_WIDTH,
                  SIM_NDS_SCREEN_HEIGHT * 2, GL_RGBA, GL_UNSIGNED_BYTE,
                  (void *)objWindowBuf);
  glProgramUniform1i(
      g2shaderProgramID,
      glGetUniformLocation(g2shaderProgramID, "objWindowTexture"),
      s_objWindowTexUnit);

  glActiveTexture(GL_TEXTURE0 + s_WindowMaskTexUnit);
  glBindTexture(GL_TEXTURE_2D, s_WindowMaskTexture);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIM_FIELD_SPRITE_WIDTH,
                 SIM_NDS_SCREEN_HEIGHT * 2, GL_RG_INTEGER, GL_UNSIGNED_BYTE,
                 G2SIM_GetWindowMasks(isSub));
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "windowMaskTexture"), s_WindowMaskTexUnit);
  glActiveTexture(GL_TEXTURE0 + s_ScanlineBlendTexUnit);
  glBindTexture(GL_TEXTURE_2D, s_ScanlineBlendTexture);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, SIM_NDS_SCREEN_HEIGHT * 2,
                 GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, G2SIM_GetScanlineBlend(isSub));
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "scanlineBlendTexture"), s_ScanlineBlendTexUnit);

  int topScreen = dispSel ? !isSub : isSub;
  glProgramUniform1i(g2shaderProgramID,
                     glGetUniformLocation(g2shaderProgramID, "topScreen"),
                     topScreen);

  // Pass bg0as3d to the shader
  glProgramUniform1i(g2shaderProgramID,
                     glGetUniformLocation(g2shaderProgramID, "bg0as3d"),
                     bg0as3d);

  // Pass master bright info to the shader
  float masterBrightFactor = isSub
                                 ? (float)(s_reg_GXS_DB_MASTER_BRIGHT & 0b11111)
                                 : (float)(s_reg_GX_MASTER_BRIGHT & 0b11111);
  if (masterBrightFactor > 16.0f) {
    masterBrightFactor = 16.0f;
  }
  glProgramUniform1f(
      g2shaderProgramID,
      glGetUniformLocation(g2shaderProgramID, "inMasterBrightFactor"),
      masterBrightFactor);
  int masterBrightMode = isSub ? ((s_reg_GXS_DB_MASTER_BRIGHT >> 14) & 3)
                               : ((s_reg_GX_MASTER_BRIGHT >> 14) & 3);
  glProgramUniform1i(
      g2shaderProgramID,
      glGetUniformLocation(g2shaderProgramID, "inMasterBrightMode"),
      masterBrightMode);
  glProgramUniform1i(g2shaderProgramID,
                     glGetUniformLocation(g2shaderProgramID, "masterBrightFirstLine"),
                     isSub ? 0 : (int)s_MasterBrightFirstLine);
  const float heldWeight = isSub ? 0.0f : HeldScreenWeight();
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "heldScreenTexture"),
                     s_HeldScreenTexUnit);
  glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "heldScreenWeight"),
                     heldWeight);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "heldScreenFirstLine"),
                     (int)s_HeldFirstLine.load());

  glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "presentationWidth"),
                     singleScreen ? PresentedWidth() : 256.0f);
  glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "borderWidth"),
                     (float)s_WindowViewWidth);
  glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "fieldWidth"),
                     (float)s_FieldViewWidth);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "fieldOverlayTiled"),
                     s_FieldOverlayTiled);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "fieldTransitionMask"),
                     isSub ? -1 : s_FieldTransitionMask);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "edgeLayer"),
                     isSub ? -1 : s_FieldEdgeLayer);
  glProgramUniform2f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "edgeRows"),
                     (float)s_FieldEdgeRows[0], (float)s_FieldEdgeRows[1]);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "fieldDarknessMask"),
                     !isSub && s_FieldDarknessMask);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "fieldMoveCutIn"),
                     !isSub && G2SIM_IsFieldMoveCutInWide());
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "screenFadeWindows"),
                     s_ScreenFadeWindows[isSub]);
  glProgramUniform4f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "fieldMoveWindow"),
                     s_reg_G2_WIN0H >> 8, s_reg_G2_WIN0V >> 8,
                     s_reg_G2_WIN0H & 255, s_reg_G2_WIN0V & 255);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "singleScreen"), singleScreen);
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "sideAverageTexture"),
                     s_SideAverageTexUnit);
  const bool averageSides = singleScreen && menuBackgroundLayers == 0 &&
                            s_FieldViewWidth == SIM_NDS_SCREEN_WIDTH && !WideUIActive() &&
                            s_WindowViewWidth > SIM_NDS_SCREEN_WIDTH && s_SideAverageReady;
  glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "sideAverageValid"), averageSides);
  glBindVertexArray(g2vertexArray);
  glBindBuffer(GL_ARRAY_BUFFER, g2vertexBuffer);
  if (averageSides) {
    GLint viewport[4];
    GLint framebuffer;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0 + s_SideAverageTexUnit);
    // Avoid sampling the texture attached to the reduction framebuffer.
    glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
    glBindFramebuffer(GL_FRAMEBUFFER, s_SideAverageFramebuffer);
    glViewport(0, 0, 256, 256);
    glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "presentationWidth"), 256.0f);
    glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "averagePass"), TRUE);
    DrawScreenQuad();
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    if (blendEnabled) {
      glEnable(GL_BLEND);
    }
    glBindTexture(GL_TEXTURE_2D, s_SideAverageTexture);
    glGenerateMipmap(GL_TEXTURE_2D);
    glProgramUniform1i(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "averagePass"), FALSE);
    glProgramUniform1f(g2shaderProgramID, glGetUniformLocation(g2shaderProgramID, "presentationWidth"),
                       s_BorderPresentationWidth);
  }
  DrawScreenQuad();
  if (!isSub) {
    CaptureHeldScreen();
  }

  // Clear out the textures
  for (int i = 0; i < 4; i++) {
    glActiveTexture(GL_TEXTURE0 + s_bgTexUnits[0]);
    glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
  }

  for (int i = 0; i < 5; i++) {
    glActiveTexture(GL_TEXTURE0 + s_objTexUnits[0]);
    glBindTexture(GL_TEXTURE_2D, dummyScreenTextureId);
  }
#ifdef SDK_TRACY_ENABLE
  TracyCZoneEnd(ctx);
#endif
}

static bool RestartPending();
static unsigned s_KeyboardDirections = 0;
static bool s_DirectionalInputFocused = true;
static bool s_WaitForJoystickNeutral = false;

static void ReleaseGameplayInput() {
  s_KeyboardDirections = 0;
  s_reg_PAD_KEYINPUT |= 0x3ff;
  *(vu16 *)HW_BUTTON_XY_BUF |= 0xc00;
  isMouseDown = 0;
  s_tpData.touch = 0;
  s_tpData.validity = 0;
  s_WaitForJoystickNeutral = true;
  sTouchCursor.Cancel();
}

static void HandleJoystickKeyDown(int aKey) {
  if (aKey == s_SIM_config.padSettings.aJoyKey) {
    // A Button
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111111111110;
  } else if (aKey == s_SIM_config.padSettings.bJoyKey) {
    // B Button
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111111111101;
  } else if (aKey == s_SIM_config.padSettings.xJoyKey) {
    // X Button
    *(vu16 *)HW_BUTTON_XY_BUF = *(vu16 *)HW_BUTTON_XY_BUF & 0b1111100000000000;
  } else if (aKey == s_SIM_config.padSettings.yJoyKey) {
    // y Button
    *(vu16 *)HW_BUTTON_XY_BUF = *(vu16 *)HW_BUTTON_XY_BUF & 0b1111010000000000;
  } else if (aKey == s_SIM_config.padSettings.lJoyKey) {
    // L
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111110111111111;
  } else if (aKey == s_SIM_config.padSettings.rJoyKey) {
    // R
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111011111111;
  } else if (aKey == s_SIM_config.padSettings.startJoyKey) {
    // Start button
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111111110111;
  } else if (aKey == s_SIM_config.padSettings.selectJoyKey) {
    // Select button
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111111111011;
  }
#ifdef SDK_BUILD_NX
  else if (aKey == 8) {
    // Left trigger on NX toggles GUI
    SIM::GUI::Toggle();
  }
#endif
}

static void HandleJoystickKeyUp(int aKey) {
  if (aKey == s_SIM_config.padSettings.aJoyKey) {
    // A Button
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000000000001;
  } else if (aKey == s_SIM_config.padSettings.bJoyKey) {
    // B Button
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000000000010;
  } else if (aKey == s_SIM_config.padSettings.xJoyKey) {
    // X Button
    *(vu16 *)HW_BUTTON_XY_BUF = *(vu16 *)HW_BUTTON_XY_BUF | 0b0000010000000000;
  } else if (aKey == s_SIM_config.padSettings.yJoyKey) {
    // y Button
    *(vu16 *)HW_BUTTON_XY_BUF = *(vu16 *)HW_BUTTON_XY_BUF | 0b0000100000000000;
  } else if (aKey == s_SIM_config.padSettings.lJoyKey) {
    // L
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000001000000000;
  } else if (aKey == s_SIM_config.padSettings.rJoyKey) {
    // R
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000100000000;
  } else if (aKey == s_SIM_config.padSettings.startJoyKey) {
    // Start button
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000000001000;
  } else if (aKey == s_SIM_config.padSettings.selectJoyKey) {
    // Select button
    s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000000000100;
  }
}

static void Set3DViewport() {
  const u32 scale = s_SIM_config.internalResolutionScale;
  const bool wide3D = s_WideUI3D && WideUIActive() && s_WideUIWidth > s_FieldViewWidth;
  const u32 width = wide3D ? s_WideUIWidth : s_FieldViewWidth;
  // A wide UI keeps the native 3D layer, shifted within the view, unless it
  // asked for a wide one: projections then keep their native horizontal scale.
  const int shift = width == SIM_NDS_SCREEN_WIDTH && WideUIActive() ? s_WideUI3DOffset : 0;
  glProgramUniform1f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "clipScaleX"),
                     wide3D ? (float)SIM_NDS_SCREEN_WIDTH / width : 1.0f);
  glViewport(((s_MaxViewWidth - width) / 2 + shift) * scale, 0,
             width * scale, SIM_NDS_SCREEN_HEIGHT * scale);
}

void SIM_SetFieldOverlayTiled(BOOL enabled) {
  s_FieldOverlayTiled = enabled;
}

void SIM_SetFieldTransitionMask(int layer) {
  s_FieldTransitionMask = layer;
}

void SIM_SetFieldEdgeRows(int layer, int firstRow, int endRow) {
  s_FieldEdgeLayer = layer;
  s_FieldEdgeRows[0] = firstRow;
  s_FieldEdgeRows[1] = endRow;
}

void SIM_SetScreenFadeWindows(BOOL main, BOOL sub) {
  s_ScreenFadeWindows[0] = main;
  s_ScreenFadeWindows[1] = sub;
}

void SIM_SetFieldMoveCutIn(BOOL enabled) {
  s_FieldMoveCutIn = enabled;
}

void SIM_SetTrainerBannerWide(BOOL enabled) {
  s_TrainerBannerWide = enabled;
}

BOOL G2SIM_IsFieldMoveCutInWide(void) {
  return s_FieldMoveCutIn && s_FieldViewWidth > SIM_NDS_SCREEN_WIDTH;
}

void SIM_SetFieldDarknessMask(BOOL enabled) {
  s_FieldDarknessMask = enabled;
}

u32 SIM_SetFieldWidescreen(BOOL enabled) {
  const u32 width = enabled && s_SIM_config.screenLayout == SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY
                        ? s_WindowViewWidth : SIM_NDS_SCREEN_WIDTH;
  if (s_FieldViewWidth != width) {
    // Geometry buffered under the previous viewport must be submitted first.
    G3SIM_FlushArray();
    G3SIM_DrawItems();
    s_FieldViewWidth = width;
    Set3DViewport();
  }
  return width;
}

u32 SIM_SetWideUI(BOOL enabled) {
  const u32 width = enabled && s_SIM_config.screenLayout == SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY
                        ? s_WindowViewWidth : SIM_NDS_SCREEN_WIDTH;
  if (s_WideUIWidth != width) {
    G3SIM_FlushArray();
    G3SIM_DrawItems();
    s_WideUIWidth = width;
    if (!enabled) {
      s_WideUI3DOffset = 0;
      s_WideUI3D = FALSE;
    }
    Set3DViewport();
  }
  return width;
}

void SIM_SetWideUISmoothBg(int layer, const u16 *field, u32 width, u32 height, const u16 *entries, u32 numEntries) {
  std::lock_guard<std::mutex> lock(s_SmoothBgMutex);
  if (!field || width == 0 || height == 0 || numEntries < 2 || layer < 0 || layer > 3) {
    s_SmoothBg.layer = -1;
    s_SmoothBg.field.clear();
    return;
  }
  if (numEntries > s_SmoothBgMaxEntries) numEntries = s_SmoothBgMaxEntries;
  s_SmoothBg.layer = layer;
  s_SmoothBg.field.resize(width * height);
  for (u32 i = 0; i < width * height; i++) s_SmoothBg.field[i] = field[i] / 65535.0f;
  s_SmoothBg.width = width;
  s_SmoothBg.height = height;
  memcpy(s_SmoothBg.entries, entries, numEntries * sizeof(u16));
  s_SmoothBg.numEntries = numEntries;
  s_SmoothBg.dirty = true;
}

void SIM_SetWideUI3D(BOOL enabled) {
  if (s_WideUI3D != enabled) {
    G3SIM_FlushArray();
    G3SIM_DrawItems();
    s_WideUI3D = enabled;
    Set3DViewport();
  }
}

void SIM_SetVignette(float x, float y, float inner, float outer, float strength, u32 keepLayers) {
  s_Vignette.x = x;
  s_Vignette.y = y;
  s_Vignette.inner = inner;
  s_Vignette.outer = outer > inner ? outer : inner + 1.0f;
  s_Vignette.strength = strength < 0.0f ? 0.0f : (strength > 1.0f ? 1.0f : strength);
  s_Vignette.keepLayers = keepLayers;
}

void SIM_SetMenuBackground(BOOL isSub, u32 layers, SIMMenuBackgroundMode mode) {
  s_MenuBackground = {isSub, layers, mode};
}

void SIM_SetWideUI3DOffset(int dots) {
  const int limit = (int)(s_MaxViewWidth - SIM_NDS_SCREEN_WIDTH) / 2;
  dots = dots < -limit ? -limit : dots > limit ? limit : dots;
  if (s_WideUI3DOffset != dots) {
    G3SIM_FlushArray();
    G3SIM_DrawItems();
    s_WideUI3DOffset = dots;
    Set3DViewport();
  }
}

void SIM_SetMasterBrightnessFirstLine(u32 line) {
  s_MasterBrightFirstLine = line > SIM_NDS_SCREEN_HEIGHT ? SIM_NDS_SCREEN_HEIGHT : line;
}

void SIM_HoldMainScreen(u32 firstLine) {
  s_HeldFirstLine = firstLine > SIM_NDS_SCREEN_HEIGHT ? SIM_NDS_SCREEN_HEIGHT : firstLine;
  s_ReleaseRequested = false;
  s_HoldCaptured = false;
  s_HoldRequested = true;
}

BOOL SIM_IsMainScreenHeld(void) {
  return s_HoldCaptured;
}

void SIM_ReleaseMainScreen(u32 frames) {
  s_ReleaseFrames = frames;
  s_ReleaseRequested = true;
}

void SIM_SetHeldMainScreenFirstLine(u32 firstLine) {
  s_HeldFirstLine = firstLine > SIM_NDS_SCREEN_HEIGHT ? SIM_NDS_SCREEN_HEIGHT : firstLine;
}

extern "C" void SIM_Autopilot_Frame(void);
extern "C" void SIM_Autopilot_BeforeSwap(int width, int height);

void *SIM_Render(void *arg) {
  SIM_Crash_SetPhase("render");

  SDL_Event Event;
  int x;
  int y;

  G3SIM_FlushArray();

  // Draw the translucent 3D stuff
  G3SIM_DrawItems();
  s3DTarget.Resolve(g3FrameBuffer);
  sFieldCoverageApplied = sFieldCoverageRepair && s_SIM_config.internalResolutionScale == 1
      && !s3DTarget.Enabled() && sFieldCoverage.Ready();
  if (sFieldCoverageApplied) sFieldCoverage.Run(g3RenderTextureId, g3FogTextureId);
  sBloomApplied = sBloom.Ready() ? sBloomRequested : 0;
  if (sBloomApplied > 0) {
    sBloom.Run(g3EmissionTextureId, s_MaxViewWidth * s_SIM_config.internalResolutionScale,
        SIM_NDS_SCREEN_HEIGHT * s_SIM_config.internalResolutionScale, s_reg_GX_POWCNT >> 15);
  }
  // At large internal resolutions, average the supersampled world instead of
  // selecting just four source texels. This also smooths edges when the MSAA
  // memory budget is exceeded. Sprite/UI layer textures keep their own filters.
  {
    GLint activeTexture, texture;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    glBindTexture(GL_TEXTURE_2D, g3RenderTextureId);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
        sAntialiasApplied ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    if (sAntialiasApplied) glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, texture);
    glActiveTexture(activeTexture);
  }

  do {
#ifdef SDK_TRACY_ENABLE
    TracyCZone(SimRenderZone, 1);
#endif
    if ((*((u32 *)HW_VBLANK_COUNT_BUF) % 10) == 0) {
      SIM_Net_SendBeaconIndication();
    }

    // Unbind 3D Framebuffer
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glUseProgram(g2shaderProgramID);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    int windowHeight;
    int windowWidth;
    int viewHeight;
    int viewWidth;
    int viewX = 0;
    int viewY = 0;
    float aspectRatio;

    SDL_GetWindowSize(window, &windowWidth, &windowHeight);
    windowWidth = windowWidth > 0 ? windowWidth : 1;
    windowHeight = windowHeight > 0 ? windowHeight : 1;
    // Round up to even logical pixels, keeping the 256px UI exactly centered.
    // The view then covers the window; PresentedWidth() crops the excess.
    const double windowLogicalWidth = 192.0 * windowWidth / windowHeight;
    const bool fullWidthMenu = s_SIM_config.screenLayout == SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY
        && s_MenuBackground.layers != 0 && s_MenuBackground.isSub == !(s_reg_GX_POWCNT >> 15)
        && windowLogicalWidth >= SIM_NDS_SCREEN_WIDTH;
    s_WindowViewWidth = 2 * (u32)ceil(fmin((double)s_MaxViewWidth, fmax(256.0,
        windowLogicalWidth)) / 2);
    // Native screens retain their capped gradient, but its outer fade fills
    // the remaining window width without widening the game projection.
    s_BorderPresentationWidth = (float)fmax((double)SIM_NDS_SCREEN_WIDTH, windowLogicalWidth);

    // Scale the viewport to the correct aspect ratio and center it
    switch (s_SIM_config.screenLayout) {
    default:
    case SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY:
      // Present the width used by this frame's projection; resized width applies next frame.
      aspectRatio = PresentedWidth() / SIM_NDS_SCREEN_HEIGHT;
      break;
    case SIM_CONFIG_SCREEN_LAYOUT_VERTICAL:
      aspectRatio = 256.0f / 384.0f;
      break;
    case SIM_CONFIG_SCREEN_LAYOUT_HORIZONTAL:
      aspectRatio = 512.0f / 192.0f;
      break;
    case SIM_CONFIG_SCREEN_LAYOUT_LARGE:
      aspectRatio = 768.0f / 384.0f;
      break;
    }

    viewWidth = windowWidth;
    // Rounded: truncating a width that fills the window can lose a row.
    viewHeight = fullWidthMenu ? windowHeight : (int)lroundf((float)windowWidth / aspectRatio);
    viewY = (windowHeight - viewHeight) / 2;
    if (viewHeight > windowHeight) {
      // Too tall to fit in the window. Scale down the width instead
      viewHeight = windowHeight;
      viewWidth = (int)lroundf((float)viewHeight * aspectRatio);
      viewX = (windowWidth - viewWidth) / 2;
      viewY = 0;
    }

    // OpenGL uses drawable pixels; mouse input remains in SDL window coordinates.
    int drawableWidth, drawableHeight;
    SDL_GL_GetDrawableSize(window, &drawableWidth, &drawableHeight);
    s_DrawableSize[0] = drawableWidth;
    s_DrawableSize[1] = drawableHeight;
    glViewport(viewX * drawableWidth / windowWidth, viewY * drawableHeight / windowHeight,
               viewWidth * drawableWidth / windowWidth, viewHeight * drawableHeight / windowHeight);

    // Set up the bounding box of the touch panel
    if (s_SIM_config.swapScreens) {
      switch (s_SIM_config.screenLayout) {
      default:
      case SIM_CONFIG_SCREEN_LAYOUT_VERTICAL:
        s_TouchPanelCoords[0] = viewX;
        s_TouchPanelCoords[1] = viewY;
        s_TouchPanelCoords[2] = viewX + viewWidth;
        s_TouchPanelCoords[3] = viewY + (viewHeight / 2);
        break;
      case SIM_CONFIG_SCREEN_LAYOUT_HORIZONTAL:
        s_TouchPanelCoords[0] = viewX;
        s_TouchPanelCoords[1] = viewY;
        s_TouchPanelCoords[2] = viewX + (viewWidth / 2);
        s_TouchPanelCoords[3] = viewY + viewHeight;
        break;
      case SIM_CONFIG_SCREEN_LAYOUT_LARGE:
        s_TouchPanelCoords[0] = viewX;
        s_TouchPanelCoords[1] = viewY;
        s_TouchPanelCoords[2] = viewX + ((viewWidth / 3) * 2);
        s_TouchPanelCoords[3] = viewY + viewHeight;
        break;
      }
    } else {
      switch (s_SIM_config.screenLayout) {
      default:
      case SIM_CONFIG_SCREEN_LAYOUT_VERTICAL:
        s_TouchPanelCoords[0] = viewX;
        s_TouchPanelCoords[1] = viewY + (viewHeight / 2);
        s_TouchPanelCoords[2] = viewX + viewWidth;
        s_TouchPanelCoords[3] = viewY + viewHeight;
        break;
      case SIM_CONFIG_SCREEN_LAYOUT_HORIZONTAL:
        s_TouchPanelCoords[0] = viewX + (viewWidth / 2);
        s_TouchPanelCoords[1] = viewY;
        s_TouchPanelCoords[2] = viewX + viewWidth;
        s_TouchPanelCoords[3] = viewY + viewHeight;
        break;
      case SIM_CONFIG_SCREEN_LAYOUT_LARGE:
        s_TouchPanelCoords[0] = viewX + ((viewWidth / 3) * 2);
        s_TouchPanelCoords[1] = viewY + (viewHeight / 2);
        s_TouchPanelCoords[2] = viewX + viewWidth;
        s_TouchPanelCoords[3] = viewY + viewHeight;
        break;
      }
    }

    if (sTouchController && (!s_SIM_config.padSettings.touchCursor ||
                             !SDL_GameControllerGetAttached(sTouchController))) {
      SDL_GameControllerClose(sTouchController);
      sTouchController = nullptr;
    }
    // A detached joystick must be closed before opening a replacement.
    if (s_SIM_SDLJoystick && !SDL_JoystickGetAttached(s_SIM_SDLJoystick)) {
      sTouchCursor.Cancel();
      SDL_JoystickClose(s_SIM_SDLJoystick);
      s_SIM_SDLJoystick = NULL;
    }
    // Check Joysticks
    if (s_SIM_SDLJoystick == NULL && SDL_NumJoysticks() >= 1) {
      s_SIM_SDLJoystick = SDL_JoystickOpen(0);
    }

    if (RestartPending()) exit(0);
    if (s_SIM_config.padSettings.touchCursor && !sTouchController && s_SIM_SDLJoystick &&
        SDL_IsGameController(0) && SDL_JoystickGetDeviceInstanceID(0) == SDL_JoystickInstanceID(s_SIM_SDLJoystick))
      sTouchController = SDL_GameControllerOpen(0);
    SIM_Autopilot_Frame();
    while (SDL_PollEvent(&Event)) {
      if (!s_DirectionalInputFocused && Event.type >= SDL_JOYAXISMOTION && Event.type <= SDL_JOYBUTTONUP) continue;
      const bool consumed = SIM::GUI::ProcessEvent(&Event);
      if (SIM::GUI::ConsumeInputReset()) ReleaseGameplayInput();
      if (consumed) continue;

      if (Event.type == SDL_WINDOWEVENT) {
        switch (Event.window.event) {
        case SDL_WINDOWEVENT_FOCUS_LOST:
          ReleaseGameplayInput();
          s_DirectionalInputFocused = false;
          break;
        case SDL_WINDOWEVENT_FOCUS_GAINED:
          s_DirectionalInputFocused = true;
          break;
        case SDL_WINDOWEVENT_CLOSE:
          exit(0);
          break;
        }
      }
      if (Event.type == SDL_KEYDOWN) {
        int keyRead = Event.key.keysym.sym;
        if (keyRead == s_SIM_config.padSettings.fullScreenKey) {
          if (!Event.key.repeat && SDL_GetKeyboardFocus() == window &&
              (SIM::GUI::IsEnabled() || !ImGui::GetIO().WantCaptureKeyboard)) {
            const bool fullScreen = !s_SIM_config.fullScreen;
            if (SDL_SetWindowFullscreen(window, fullScreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) == 0) {
              s_SIM_config.fullScreen = fullScreen;
              SIM_Config_SaveConfigFile(&s_SIM_config);
            } else {
              SDL_Log("Could not toggle fullscreen: %s", SDL_GetError());
            }
          }
          continue;
        }
        if (keyRead == s_SIM_config.padSettings.aKey) {
          // A Button
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111111111110;
        } else if (keyRead == s_SIM_config.padSettings.bKey) {
          // B Button
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111111111101;
        } else if (keyRead == s_SIM_config.padSettings.xKey) {
          // X Button
          *(vu16 *)HW_BUTTON_XY_BUF =
              *(vu16 *)HW_BUTTON_XY_BUF & 0b1111100000000000;
        } else if (keyRead == s_SIM_config.padSettings.yKey) {
          // y Button
          *(vu16 *)HW_BUTTON_XY_BUF =
              *(vu16 *)HW_BUTTON_XY_BUF & 0b1111010000000000;
        } else if (keyRead == s_SIM_config.padSettings.upKey) {
          // Dpad Up
          s_KeyboardDirections |= 0x40u;
        } else if (keyRead == s_SIM_config.padSettings.downKey) {
          // Dpad Down
          s_KeyboardDirections |= 0x80u;
        } else if (keyRead == s_SIM_config.padSettings.leftKey) {
          // Dpad Left
          s_KeyboardDirections |= 0x20u;
        } else if (keyRead == s_SIM_config.padSettings.rightKey) {
          // Dpad Right
          s_KeyboardDirections |= 0x10u;
        } else if (keyRead == s_SIM_config.padSettings.lKey) {
          // L
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111110111111111;
        } else if (keyRead == s_SIM_config.padSettings.rKey) {
          // R
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111011111111;
        } else if (keyRead == s_SIM_config.padSettings.startKey) {
          // Start button
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111111110111;
        } else if (keyRead == s_SIM_config.padSettings.selectKey) {
          // Select button
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT & 0b1111111111111011;
        }
      }
      if (Event.type == SDL_KEYUP) {
        int keyRead = Event.key.keysym.sym;
        if (keyRead == s_SIM_config.padSettings.aKey) {
          // A Button
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000000000001;
        } else if (keyRead == s_SIM_config.padSettings.bKey) {
          // B Button
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000000000010;
        } else if (keyRead == s_SIM_config.padSettings.xKey) {
          // X Button
          *(vu16 *)HW_BUTTON_XY_BUF =
              *(vu16 *)HW_BUTTON_XY_BUF | 0b0000010000000000;
        } else if (keyRead == s_SIM_config.padSettings.yKey) {
          // y Button
          *(vu16 *)HW_BUTTON_XY_BUF =
              *(vu16 *)HW_BUTTON_XY_BUF | 0b0000100000000000;
        } else if (keyRead == s_SIM_config.padSettings.upKey) {
          // Dpad Up
          s_KeyboardDirections &= ~0x40u;
        } else if (keyRead == s_SIM_config.padSettings.downKey) {
          // Dpad Down
          s_KeyboardDirections &= ~0x80u;
        } else if (keyRead == s_SIM_config.padSettings.leftKey) {
          // Dpad Left
          s_KeyboardDirections &= ~0x20u;
        } else if (keyRead == s_SIM_config.padSettings.rightKey) {
          // Dpad Right
          s_KeyboardDirections &= ~0x10u;
        } else if (keyRead == s_SIM_config.padSettings.lKey) {
          // L
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000001000000000;
        } else if (keyRead == s_SIM_config.padSettings.rKey) {
          // R
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000100000000;
        } else if (keyRead == s_SIM_config.padSettings.startKey) {
          // Start button
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000000001000;
        } else if (keyRead == s_SIM_config.padSettings.selectKey) {
          // Select button
          s_reg_PAD_KEYINPUT = s_reg_PAD_KEYINPUT | 0b0000000000000100;
        }
      }
      if (Event.type == SDL_JOYBUTTONDOWN) {
        HandleJoystickKeyDown(Event.jbutton.button);
      }
      if (Event.type == SDL_JOYBUTTONUP) {
        HandleJoystickKeyUp(Event.jbutton.button);
      }
      if (Event.type == SDL_JOYHATMOTION) {
        if (Event.jhat.value == SDL_HAT_CENTERED) {
          // send keyUp event for all hats
          HandleJoystickKeyUp(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_UP);
          HandleJoystickKeyUp(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_DOWN);
          HandleJoystickKeyUp(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_LEFT);
          HandleJoystickKeyUp(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_RIGHT);
        } else {
          if (Event.jhat.value & SDL_HAT_UP) {
            HandleJoystickKeyDown(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_UP);
          } else {
            HandleJoystickKeyUp(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_UP);
          }
          if (Event.jhat.value & SDL_HAT_DOWN) {
            HandleJoystickKeyDown(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_DOWN);
          } else {
            HandleJoystickKeyUp(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_DOWN);
          }
          if (Event.jhat.value & SDL_HAT_LEFT) {
            HandleJoystickKeyDown(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_LEFT);
          } else {
            HandleJoystickKeyUp(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_LEFT);
          }
          if (Event.jhat.value & SDL_HAT_RIGHT) {
            HandleJoystickKeyDown(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_RIGHT);
          } else {
            HandleJoystickKeyUp(SIM_CONFIG_JOY_HAT_MASK | SDL_HAT_RIGHT);
          }
        }
      }
      if (Event.type == SDL_JOYAXISMOTION) {
        if (Event.jaxis.value > s_SIM_config.padSettings.joyAxisDeadzone ||
            Event.jaxis.value <
                (s_SIM_config.padSettings.joyAxisDeadzone * -1)) {
          if (Event.jaxis.value > 0) {
            HandleJoystickKeyDown(Event.jaxis.axis |
                                  SIM_CONFIG_JOY_AXIS_PLUS_MASK);
            HandleJoystickKeyUp(Event.jaxis.axis |
                                SIM_CONFIG_JOY_AXIS_MINUS_MASK);
          } else {
            HandleJoystickKeyDown(Event.jaxis.axis |
                                  SIM_CONFIG_JOY_AXIS_MINUS_MASK);
            HandleJoystickKeyUp(Event.jaxis.axis |
                                SIM_CONFIG_JOY_AXIS_PLUS_MASK);
          }
        } else {
          HandleJoystickKeyUp(Event.jaxis.axis | SIM_CONFIG_JOY_AXIS_PLUS_MASK);
          HandleJoystickKeyUp(Event.jaxis.axis |
                              SIM_CONFIG_JOY_AXIS_MINUS_MASK);
        }
      }
      if (Event.type == SDL_MOUSEBUTTONDOWN || (Event.type == SDL_MOUSEMOTION && !sTouchCursor.down))
        sTouchCursor.Cancel();
      if (Event.type == SDL_MOUSEBUTTONDOWN && s_SIM_config.screenLayout != SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY) {
        isMouseDown = 1;
        s_tpData.validity = 0;
        s_tpData.touch = 1;
      }
      if (Event.type == SDL_MOUSEBUTTONUP) {
        isMouseDown = 0;
        s_tpData.validity = 0;
        s_tpData.touch = 0;
      }
    }
    // Polling keeps overlapping bindings, remapping, disconnects and live
    // deadzone changes independent of the order of SDL release events.
    unsigned joystickDirections = s_DirectionalInputFocused && !SIM::GUI::IsEnabled()
        ? SIM::Input::JoystickDirections(s_SIM_SDLJoystick, s_SIM_config.padSettings) : 0;
    if (s_WaitForJoystickNeutral) {
      if (!joystickDirections) s_WaitForJoystickNeutral = false;
      joystickDirections = 0;
    }
    if (SIM::GUI::IsEnabled()) ReleaseGameplayInput();
    s_reg_PAD_KEYINPUT = SIM::Input::ApplyDirections(
        s_reg_PAD_KEYINPUT, s_KeyboardDirections, joystickDirections);

    SDL_GetMouseState(&x, &y);

    sTouchCursor.Update(s_SIM_SDLJoystick, sTouchController, s_SIM_config.padSettings,
                        sFullFrameTime / 1000000000.0f, !s_DirectionalInputFocused ||
                        SIM::GUI::IsEnabled() || SIM::GUI::IsGameLogicPaused() || isMouseDown);
    // Single-screen games opt in per overlay through SIM_ReadTouchCursor.
    if (s_SIM_config.screenLayout != SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY && sTouchCursor.active) {
      s_tpData.x = (u16)sTouchCursor.x;
      s_tpData.y = (u16)sTouchCursor.y;
      s_tpData.validity = 0;
      s_tpData.touch = sTouchCursor.down;
    } else if (s_SIM_config.screenLayout != SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY && (u32)x >= s_TouchPanelCoords[0] && (u32)x <= s_TouchPanelCoords[2] &&
        (u32)y >= s_TouchPanelCoords[1] && (u32)y <= s_TouchPanelCoords[3]) {
      if (!isMouseDown) s_tpData.touch = 0;
      s_tpData.x = (u16)map(x, s_TouchPanelCoords[0], s_TouchPanelCoords[2], 0,
                            SIM_NDS_SCREEN_WIDTH);
      s_tpData.y = (u16)map(y, s_TouchPanelCoords[1], s_TouchPanelCoords[3], 0,
                            SIM_NDS_SCREEN_HEIGHT);
    } else {
      s_tpData.validity = 0;
      s_tpData.touch = 0;
    }

    SIM::GUI::NewFrame();
    SIM::GUI::Main();
    if (SIM::GUI::ConsumeInputReset()) ReleaseGameplayInput();
    UpdateFastForward(window);

    // HBlank prepares the registers for the next scanline. Capture both
    // engines before each callback, with real VCOUNT and HBlank status.
    const u16 savedDisplayStatus = s_reg_GX_DISPSTAT;
    for (u32 line = 0; line < SIM_NDS_SCREEN_HEIGHT; line++) {
      s_reg_GX_VCOUNT = line;
      s_reg_GX_DISPSTAT &= ~(REG_GX_DISPSTAT_HBLK_MASK | REG_GX_DISPSTAT_VBLK_MASK);
      G2SIM_CaptureScanline(line);
      s_reg_GX_DISPSTAT |= REG_GX_DISPSTAT_HBLK_MASK;
      MIi_ExecuteHBlankDma();
      if ((s_reg_GX_DISPSTAT & REG_GX_DISPSTAT_HBI_MASK) && (OS_GetIrqMask() & OS_IE_H_BLANK))
        OS_IRQTable[OS_IE_H_BLANK - 1]();
    }
    const u16 statusMask = REG_GX_DISPSTAT_HBLK_MASK | REG_GX_DISPSTAT_VBLK_MASK;
    s_reg_GX_DISPSTAT = (s_reg_GX_DISPSTAT & ~statusMask) | (savedDisplayStatus & statusMask);
    s_reg_GX_VCOUNT = SIM_NDS_SCREEN_HEIGHT;

    // Draw MAIN engine
    DrawEngine(FALSE);

    // SUB engine
    DrawEngine(TRUE);

    // Run VBlank Interrupt
    s_reg_GX_DISPSTAT |= REG_GX_DISPSTAT_VBLK_MASK;
    OS_IRQTable[OS_IE_V_BLANK - 1]();
    s_HW_INTR_CHECK_BUF |= 1;
    *((u32 *)HW_VBLANK_COUNT_BUF) = *((u32 *)HW_VBLANK_COUNT_BUF) + 1;

    // HBlank continues during VBlank; battle panels restore their offsets here.
    for (u32 line = SIM_NDS_SCREEN_HEIGHT; line < 263; line++) {
      s_reg_GX_VCOUNT = line;
      s_reg_GX_DISPSTAT |= REG_GX_DISPSTAT_HBLK_MASK;
      if ((s_reg_GX_DISPSTAT & REG_GX_DISPSTAT_HBI_MASK) && (OS_GetIrqMask() & OS_IE_H_BLANK))
        OS_IRQTable[OS_IE_H_BLANK - 1]();
      s_reg_GX_DISPSTAT &= ~REG_GX_DISPSTAT_HBLK_MASK;
    }
    s_reg_GX_VCOUNT = SIM_NDS_SCREEN_HEIGHT;
    s_reg_GX_DISPSTAT = (s_reg_GX_DISPSTAT & ~statusMask) | (savedDisplayStatus & statusMask);

    DrawTouchCursor(windowWidth, windowHeight);
    SIM::GUI::Render();

    // Calculate frametime
    struct timespec curTime;
    clock_gettime(CLOCK_MONOTONIC, &curTime);
    u64 frameNs;
    frameNs = ((curTime.tv_sec - s_SIM_lastFrameEnd.tv_sec) * 1000000000) +
              (curTime.tv_nsec - s_SIM_lastFrameEnd.tv_nsec);
    sRenderFrameTime = frameNs;

#ifdef SDK_TRACY_ENABLE
    TracyCZoneEnd(SimRenderZone);
#endif
    EndGPUProfile();
    const bool paced = sFastForwardActive || s_SIM_config.capFrameRate;
    const int swapInterval = SDL_GL_GetSwapInterval();
    const u64 budget = sFastForwardActive
                          ? (u64)(sNormalFrameBudgetNs / sEffectiveSpeed)
                          : sNormalFrameBudgetNs;
    const u64 frameStart = (u64)s_SIM_lastFrameEnd.tv_sec * 1000000000 + s_SIM_lastFrameEnd.tv_nsec;
    u64 deadline = paced ? sFramePacer.target(frameStart, budget, swapInterval) : 0;
    if (!paced) sFramePacer.reset();
    const u64 profileWaitStart = SIM_ProfileNow();
    // With VSync, submit before waiting. A full software wait before swap can
    // miss a refresh. The post-swap deadline keeps simulation speed bounded on
    // high-refresh displays and on drivers that ignore the swap interval.
    if (paced && swapInterval == 0) WaitForFrameDeadline(deadline);
    const u64 profileSwapStart = SIM_ProfileNow();
    SIM_Autopilot_BeforeSwap(drawableWidth, drawableHeight);
    SDL_GL_SwapWindow(window);
    const u64 profileSwapEnd = SIM_ProfileNow();
    if (paced && swapInterval != 0) WaitForFrameDeadline(deadline);
    const u64 profileWaitEnd = SIM_ProfileNow();
    if (paced) sFramePacer.finish(FrameClockNs());
    const u32 previousResolution = s_SIM_config.internalResolutionScale;
    ApplyPendingInternalResolution();
    ApplyPending3DAntialiasing(previousResolution != s_SIM_config.internalResolutionScale);

    //Calculate full frametime (after swap)
    clock_gettime(CLOCK_MONOTONIC, &curTime);
    frameNs = ((curTime.tv_sec - s_SIM_lastFrameEnd.tv_sec) * 1000000000) +
              (curTime.tv_nsec - s_SIM_lastFrameEnd.tv_nsec);
    sFullFrameTime = frameNs;
    SIM_ProfileFrame(sRenderFrameTime, profileSwapStart - profileWaitStart + profileWaitEnd - profileSwapEnd, profileSwapEnd - profileSwapStart, frameNs, SDL_GL_GetSwapInterval(), sEffectiveSpeed);


    clock_gettime(CLOCK_MONOTONIC, &s_SIM_lastFrameEnd);
#ifdef SDK_TRACY_ENABLE
    TracyCFrameMark;
#endif

    s_numG3CommandsThisFrame = 0;
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);
    s_curPolygonAttr.alpha = 1.0f;

    SIM_Crash_Heartbeat();
  } while (SIM::GUI::IsGameLogicPaused());
  SIM_Crash_SetPhase("game");
  // Bind 3D Framebuffer & Renderbuffer
  glBindFramebuffer(GL_FRAMEBUFFER, s3DTarget.DrawFramebuffer(g3FrameBuffer));
  glBindRenderbuffer(GL_RENDERBUFFER, g3RenderBufferId);

  // Restore the view that was selected by the game for this frame.
  Set3DViewport();

  // Activate 3D shader
  glUseProgram(g3shaderProgramID);
  G3SIM_SetFieldEffect(0, 0);
  const float noContactShadow[8] = {};
  G3SIM_SetFieldContactShadow(noContactShadow);
  SIM_SetFieldEmissionDebug(FALSE);
  // Enhancements are opt-in per field frame, including native-width fields.
  sFieldCoverageRepair = false;
  ResetFieldGrade();
  glProgramUniform4f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "atmosphereFog"), 0, 0, 0, 0);
  glProgramUniform1i(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "fieldWorld"), 0);
  glProgramUniform1f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "fieldWetness"), 0);
  glProgramUniform4f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "rain"), 0, 0, 0, 0);
  sCapturedScene.last = sCapturedScene.current;
  sCapturedScene.current = false;
  glProgramUniform4f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "groundMist"), 0, 0, 0, 0);
  glProgramUniform4f(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "canopyLight"), 0, 0, 0, 0);
  glProgramUniform1i(g3shaderProgramID, glGetUniformLocation(g3shaderProgramID, "emitterCount"), 0);
  G3SIM_EndFieldEmitterCollection();
  G3SIM_SetFieldSurface(0);
  sBloomRequested = 0;

  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
  // Fog state belongs to the last visible polygon, including translucent beams.
  glEnablei(GL_BLEND, 0);
  glDisablei(GL_BLEND, 1);
  // Emission is blended like color so translucent surfaces partly occlude it.
  glEnablei(GL_BLEND, 2);

  glCullFace(GL_FRONT);
  glFrontFace(GL_CW);

  BeginGPUProfile();
  return nullptr;
}

// Get the rendering time in nanoseconds
u64 SIM_GetRenderFrameTime() {
  return sRenderFrameTime;
}

// Get the full frame time (including vsync wait) in nanoseconds
u64 SIM_GetFullFrameTime() {
  return sFullFrameTime;
}

void SIM_PreRenderVBlank() { SDL_SemPost(vcountVblankSemaphore); }

void SIM_PostRenderVBlank() {
  if (G3SIM_SwapBuffersCalledThisFrame()) {
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glStencilMask(0xff);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    G3SIM_ResetSwapBuffersCall();
  }
  // Reset Vcount
  s_reg_GX_VCOUNT = 0;
  SDL_SemPost(vcountResetSemaphore);
}

const char * SIM_GetLibntrGitHash() {
  return SIM_LIBNTR_GIT_HASH;
}

const char * SIM_GetProjectGitHash() {
  return SIM_PROJECT_GIT_HASH;
}

#ifdef _WIN32
int main(int argc, char *argv[]);

int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE hInstPrev, PSTR cmdline,
                     int cmdshow) {
  return main(__argc, __argv);
}
#endif

static const char *const kResetParameterVariable = "SIM_RESET_PARAMETER";
static std::atomic<bool> sRestartRequested = false;
static std::atomic<u32> sRestartParameter = 0;
static char **sArguments;

void SIM_RequestRestart(u32 resetParameter) {
  sRestartParameter = resetParameter;
  sRestartRequested = true;
}

static bool RestartPending() { return sRestartRequested; }

// Registered first, so it runs after every other exit handler has saved and closed its files.
static void RestartAtExit() {
  if (!sRestartRequested) return;
  SDL_setenv(kResetParameterVariable, std::to_string(sRestartParameter.load()).c_str(), 1);
  fflush(stdout);
  fflush(stderr);
#if defined(SDK_BUILD_WIN64)
  wchar_t path[MAX_PATH];
  const DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH);
  STARTUPINFOW startup = {};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process = {};
  if (length && length < MAX_PATH &&
      CreateProcessW(path, GetCommandLineW(), NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
  }
#elif defined(SDK_BUILD_LINUX)
  // The new program inherits this thread's signal mask.
  sigset_t none;
  sigemptyset(&none);
  pthread_sigmask(SIG_SETMASK, &none, NULL);
  execv("/proc/self/exe", sArguments);
  perror("Could not restart the game");
#endif
}

int main(int argc, char *argv[]) {
  sArguments = argv;
  atexit(RestartAtExit);
#ifdef SDK_BUILD_NX
  // Start up libnx sockets
  socketInitializeDefault();
#endif

#ifdef TRACY_ENABLE
  // Start up Tracy profiler
  ___tracy_startup_profiler();

  while (!TracyCIsStarted) {
    SDL_Delay(1);
  }
#endif

  // Start up debug system
  SIM_Dbg_Init();
  SIM_ProfileInit();

  for (int arg = 1; arg < argc; arg++) {
    if (strcmp(argv[arg], "--print-config") == 0) {
      SIM_ConfigCheck_SetPrintOnly(TRUE);
    }
  }

  // Load default config
  SIM_Config_LoadDefaults(&s_SIM_config);

  // Load configuration file
  if (!SIM_Config_LoadConfigFile(&s_SIM_config) && !SIM_ConfigCheck_PrintOnly()) {
    // Config file does not exist. Save config file with defaults
    SIM_Config_SaveConfigFile(&s_SIM_config);
  }

  if (SIM_ConfigCheck_PrintOnly()) {
    SIM_Config_PrintEffective(&s_SIM_config, stdout);
    // Without a window or system: NitroMain loads the project's configs, prints them and exits before
    // starting the game
    NitroMain();
    return 0;
  }

  if (s_SIM_config.writeLogFile) SIM_Log_Open();
  SIM_Crash_Install(s_SIM_config.crashHandler, s_SIM_config.stallWatchdogSeconds);
#if defined(SDK_BUILD_LINUX) || defined(SDK_BUILD_WIN64)
  SIM::LayeredFS::Init(s_SIM_config.layeredFS);
  SIM::Slot2::Init(s_SIM_config.agbRom);
#endif

  // Initialize Nitro registers
  s_reg_PAD_KEYINPUT = 0x3ff;
  *(vu16 *)HW_BUTTON_XY_BUF = 0b0111110000000000;

  memset(s_HW_OAM, 0, sizeof(s_HW_OAM));
  memset(s_HW_DB_OAM, 0, sizeof(s_HW_DB_OAM));

  s_reg_GX_VRAMCNT_A = 0;
  s_reg_GX_VRAMCNT_B = 0;
  s_reg_GX_VRAMCNT_C = 0;
  s_reg_GX_VRAMCNT_D = 0;
  s_reg_GX_VRAMCNT_E = 0;
  s_reg_GX_VRAMCNT_F = 0;
  s_reg_GX_VRAMCNT_G = 0;
  s_reg_GX_VRAMCNT_H = 0;
  s_reg_GX_VRAMCNT_I = 0;

  WIN_Init_sTexStartAddrTable();
  WIN_Init_sTexPlttStartAddrTable();

  // Read the first 0x160 bytes of the rom and put it in the HW_ROM_HEADER_BUF
  FILE *romFile;
  romFile = fopen("header.bin", "rb");

  if (romFile != NULL) {
    // Read the fields of the struct
    fread((void *)HW_ROM_HEADER_BUF, 1, 0x160, romFile);
    fclose(romFile);
  }

  CARDRomHeader *cardHeader = (CARDRomHeader *)(HW_ROM_HEADER_BUF);

#ifdef LIBNTR_CARD_GAME_CODE
  const char *gameCode = LIBNTR_CARD_GAME_CODE;
  memcpy(&cardHeader->game_code, gameCode, sizeof(u32));
#endif
#ifdef LIBNTR_CARD_MAKER_CODE
  const char *makerCode = LIBNTR_CARD_MAKER_CODE;
  memcpy(&cardHeader->maker_code, makerCode, sizeof(u16));
#endif

  memset((void *)HW_MAIN_MEM_SHARED, 0, 0x160);

  if (const char *parameter = SDL_getenv(kResetParameterVariable)) {
    *(u32 *)HW_RESET_PARAMETER_BUF = (u32)strtoul(parameter, NULL, 10);
    SDL_setenv(kResetParameterVariable, "", 1);
  }

  SIM_pxiInit();


  // Initialize mosaic table
  u32 i;
  u32 j;
  for (i = 0; i < 16; i++) {
    for (j = 0; j < 256; j++) {
      int offset = j % (i + 1);
      s_mosaicTable[i][j] = offset;
    }
  }

  SND_ExChannelInit();
  SND_SeqInit();

  // Zero out some shared memory
  memset(s_HW_BG_PLTT, 0, sizeof(s_HW_BG_PLTT));
  memset(s_HW_OBJ_PLTT, 0, sizeof(s_HW_OBJ_PLTT));
  memset(s_HW_DB_BG_PLTT, 0, sizeof(s_HW_DB_BG_PLTT));
  memset(s_HW_DB_OBJ_PLTT, 0, sizeof(s_HW_DB_OBJ_PLTT));
  memset(s_HW_BG_VRAM, 0, sizeof(s_HW_BG_VRAM));
  memset(s_HW_DB_BG_VRAM, 0, sizeof(s_HW_DB_BG_VRAM));
  memset(s_HW_OBJ_VRAM, 0, sizeof(s_HW_OBJ_VRAM));
  memset(s_HW_DB_OBJ_VRAM, 0, sizeof(s_HW_DB_OBJ_VRAM));

  // Zero out some registers
  s_reg_G2_BG0CNT = 0;
  s_reg_G2_BG1CNT = 0;
  s_reg_G2_BG2CNT = 0;
  s_reg_G2_BG3CNT = 0;

  s_reg_G2S_DB_BG0CNT = 0;
  s_reg_G2S_DB_BG1CNT = 0;
  s_reg_G2S_DB_BG2CNT = 0;
  s_reg_G2S_DB_BG3CNT = 0;

  // Set up OS NVRAM Config
  SIM_Config_SetOSNVRAMConfig(&s_SIM_config);

  SDL_CreateThread(SIM_procPxiThread, "PXI", NULL);
  SDL_CreateThread(SIM_procPxi7to9Thread, "PXI7to9", NULL);

  SIM_WM_InitCallbackLock();
  WM_sp_SIM_init();

#ifdef SDK_BUILD_WIN64
  SetConsoleOutputCP(65001);
#endif

  SIM_RenderInit(NULL);
  if (FILE *log = SIM_Log_File()) {
    // glGetString is a null pointer when no context could be made
    if (glGetString) {
      fprintf(log, "[log] renderer: %s, OpenGL %s\n", SIM_GetGraphicsRenderer(), (const char *)glGetString(GL_VERSION));
    } else {
      fprintf(log, "[log] renderer: no OpenGL context\n");
    }
    fflush(log);
  }
  G3SIM_DrawInit();
  atexit([] { sFieldCoverage.Destroy(); sSceneCapture.Destroy(); s3DTarget.Destroy(); G3SIM_ClearTextureCache(); });

// Init Sockets (only needed on windows)
#ifdef SDK_BUILD_WIN64
  WSADATA wsa;

  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    printf("Failed to initialize winsock. Error Code : %d", WSAGetLastError());
    return 1;
  }
#endif

  SIM_Net_Init();
  SIM_Net_StartThread();

  if (argc >= 2) {
    if (strcmp(argv[1], "--net-host") == 0) {
      SIM_Net_StartHost();
      SDL_SetWindowTitle(window, "Host");
    }
    if (strcmp(argv[1], "--net-client") == 0) {
      SIM_Net_StartClient(s_SIM_config.netSettings.serverIp);
      SDL_SetWindowTitle(window, "Client");
    }
  }

  NitroMain();
  return 0;
}
