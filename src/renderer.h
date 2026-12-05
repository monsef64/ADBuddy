// ADBuddy - Clay render command executor for raylib (UTF-8 aware) + vector icons
#ifndef ADBUDDY_RENDERER_H
#define ADBUDDY_RENDERER_H

#include "clay.h"

typedef enum FontId {
    FONT_BODY = 0,     // regular, 13px em
    FONT_SMALL,        // regular, 11.5px em
    FONT_MEDIUM,       // medium, 13px em
    FONT_TITLE,        // medium, 16px em
    FONT_HUGE,         // medium, 22px em
    FONT_COUNT
} FontId;

typedef enum IconId {
    ICON_NONE = 0,
    ICON_FOLDER,
    ICON_FILE,
    ICON_FILE_IMAGE,
    ICON_FILE_VIDEO,
    ICON_FILE_AUDIO,
    ICON_FILE_ARCHIVE,
    ICON_FILE_APK,
    ICON_FILE_TEXT,
    ICON_FILE_DOC,
    ICON_UP,
    ICON_REFRESH,
    ICON_HOME,
    ICON_PLUS,
    ICON_TRASH,
    ICON_PHONE,
    ICON_COMPUTER,
    ICON_UPLOAD,
    ICON_DOWNLOAD,
    ICON_CHEVRON_DOWN,
    ICON_CHEVRON_RIGHT,
    ICON_CHECK,
    ICON_CLOSE,
    ICON_PENCIL,
    ICON_EYE,
    ICON_PACKAGE,
    ICON_FOLDER_PLUS,
    ICON_ARROW_RIGHT,
    ICON_ARROW_LEFT,
    ICON_ANDROID,
    ICON_WARNING,
    ICON_LINK,
    ICON_INFO,
    ICON_FILES,
    ICON_EXTERNAL,
    ICON_SUN,
    ICON_MOON,
    ICON_GEAR,
    ICON_PLAY,
    ICON_PAUSE,
    ICON_VOLUME,
    ICON_MUTE,
    ICON_ZOOM_IN,
    ICON_ZOOM_OUT,
    ICON_FIT,
    ICON_ROTATE,
    ICON_CHEVRON_LEFT,
    ICON_MUSIC,
    ICON_IMAGE,
    ICON_MINUS,
    ICON_DRIVE,          // fixed disk
    ICON_USB_DRIVE,      // removable
    ICON_NETWORK_DRIVE,
    ICON_DISC,
    ICON_MIRROR,         // phone screen (mirroring)
    ICON_NAV_BACK,       // Android navigation: triangle
    ICON_NAV_HOME,       //                     circle
    ICON_NAV_RECENTS,    //                     square
    ICON_POWER,
    ICON_VOLUME_UP,
    ICON_VOLUME_DOWN,
    ICON_BELL,
    ICON_POPOUT,         // move into its own window
    ICON_DOCK,           // attach to the main window
    ICON_SCREEN_OFF,
    ICON_COUNT
} IconId;

// Clay custom element data: every struct starts with its kind.
typedef enum CustomKind { CUSTOM_ICON = 0, CUSTOM_IMAGE, CUSTOM_SPINNER } CustomKind;

typedef struct IconData {
    int        kind;      // CUSTOM_ICON
    IconId     icon;
    Clay_Color color;
} IconData;

// A texture drawn inside the element's box (clipped to it): centred, offset by
// (offX, offY), scaled and rotated in 90 degree steps. Used by the media viewer.
typedef struct ImageData {
    int          kind;    // CUSTOM_IMAGE
    unsigned int texId;
    int          texW, texH;
    int          srcY;    // first row in the texture (texture atlases / GIF frames)
    float        scale;
    float        offX, offY;
    int          rotation;   // quarter turns clockwise
    bool         checker;    // draw a transparency checkerboard behind the image
} ImageData;

typedef struct SpinnerData {
    int        kind;      // CUSTOM_SPINNER
    float      time;
    Clay_Color color;
} SpinnerData;

// Loads embedded fonts at the given UI scale (call again when the scale changes).
void renderer_load_fonts(float scale);
void renderer_unload_fonts(void);
int  renderer_font_size(FontId id);   // pixel size for the current scale

Clay_Dimensions renderer_measure_text(Clay_StringSlice text, Clay_TextElementConfig *config, void *userData);
void renderer_draw(Clay_RenderCommandArray commands);
// Sets the embedded application icon on the window.
void renderer_set_window_icon(void);

#endif
