#ifndef SIM_CONFIG_H
#define SIM_CONFIG_H

#include <nitro.h>
#include <stdio.h>

typedef enum {
    SIM_CONFIG_SCREEN_LAYOUT_VERTICAL, /* Vertical screen layout (like a real DS) */
    SIM_CONFIG_SCREEN_LAYOUT_HORIZONTAL, /* DS screens side by side */
    SIM_CONFIG_SCREEN_LAYOUT_LARGE, /* One large screen and one small screen next to it */
    SIM_CONFIG_SCREEN_LAYOUT_TOP_ONLY /* Physical top display, up to 21:9 */
} SIM_config_screen_layout_type;

#define SIM_CONFIG_JOY_HAT_MASK (0x10000)
#define SIM_CONFIG_JOY_AXIS_PLUS_MASK (0x20000)
#define SIM_CONFIG_JOY_AXIS_MINUS_MASK (0x40000)
#define SIM_CONFIG_JOY_INVALID_KEY (-1)
#define SIM_CONFIG_JOY_DEFAULT_DEADZONE (32767 / 4)
#define SIM_CONFIG_JOY_MAX_DEADZONE (32767 * 95 / 100)

typedef struct {
    int aKey;
    int bKey;
    int xKey;
    int yKey;
    int upKey;
    int downKey;
    int leftKey;
    int rightKey;
    int lKey;
    int rKey;
    int startKey;
    int selectKey;
    int guiKey;
    int fastForwardKey;
    int fullScreenKey;
    int swapScreensKey;

    // Joystick keys
    int joyAxisDeadzone;
    int aJoyKey;
    int bJoyKey;
    int xJoyKey;
    int yJoyKey;
    int upJoyKey;
    int downJoyKey;
    int leftJoyKey;
    int rightJoyKey;
    int upJoyKeySecondary;
    int downJoyKeySecondary;
    int leftJoyKeySecondary;
    int rightJoyKeySecondary;
    int lJoyKey;
    int rJoyKey;
    int startJoyKey;
    int selectJoyKey;
    BOOL touchCursor;
    int touchJoyKey, touchRightAxis, touchDownAxis; /* -1 uses the SDL controller mapping */
    int touchSpeed; /* DS pixels per second */
} SIM_config_pad_settings_type;

enum {
    SIM_NET_AUTOMATIC,
    SIM_NET_LOCAL,
    SIM_NET_MANUAL,
    SIM_NET_DISABLED
};

typedef struct {
    int mode;
    char serverIp[16]; /* IP of the last server connected to through Net */
} SIM_config_net_settings_type;

typedef struct {
    u32 internalResolutionScale; /* 3D rendering internal resolution scale factor */
    u8 masterVolume; /* Master sound volume (0-127) */
    u32 windowWidth; /* Initial width of the window. If set to 0, will use the default width for the screen layout */
    u32 windowHeight; /* Initial height of the window. If set to 0, will use default height for the screen layout */
    u8 fullScreen; /* TRUE to enable fullscreen */
    SIM_config_screen_layout_type screenLayout; /* DS screen layout */
    BOOL swapScreens; /* Swap screen positions */
    u8 vsyncInterval; /* Vertical sync interval. Set to 0 to disable vsync, 1 every vblank, 2 every second vblank etc*/
    u8 capFrameRate; /* Should the frame rate be capped to 60 fps? */
    float fastForwardMultiplier; /* Speed while holding the fast-forward key, from 1x to 10x. */
    int menuScalePercent; /* 0: automatic; otherwise 100-200 percent in steps of 25. */
    BOOL pauseWhileMenuOpen;
    BOOL writeLogFile; /* Copy stdout and stderr into log.txt */
    BOOL crashHandler; /* Write crash reports to log.txt */
    int stallWatchdogSeconds; /* Report when no frame is shown for this long; 0 turns it off */
    u8 macAddr[6]; /* MAC address */
    SIM_config_pad_settings_type padSettings; /* Input pad settings */
    NVRAMConfig osNvramConfig; /* OS NVRAM config */
    SIM_config_net_settings_type netSettings; /* Net Settings */
    BOOL layeredFS;
    BOOL graphicsStats;
    char agbRom[160]; /* Filename in ctrdg, empty for an unused Slot-2 */
    char shaderPack[160]; /* Folder under shaderpacks, empty for built-in shaders */
    BOOL shaderFullScreen;
    BOOL shaderLiveReload;
} SIM_config_type;

#ifdef __cplusplus
extern "C" {
#endif

BOOL SIM_Config_LoadConfigFile(SIM_config_type * aConfig);
float SIM_Config_ValidateFastForwardMultiplier(float multiplier);
void SIM_Config_LoadDefaults(SIM_config_type * aConfig);
BOOL SIM_Config_ValidShaderPack(const char *name);
void SIM_Config_SaveConfigFile(SIM_config_type * aConfig);
// Lists every setting with where its value came from (--print-config)
void SIM_Config_PrintEffective(const SIM_config_type * aConfig, FILE * out);
void SIM_Config_SetOSNVRAMConfig(SIM_config_type * aConfig);

#ifdef __cplusplus
}
#endif

#endif
