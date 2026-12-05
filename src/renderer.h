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
    ICON_COUNT
} IconId;

// Passed as Clay custom element data.
typedef struct IconData {
    IconId     icon;
    Clay_Color color;
} IconData;

// Loads embedded fonts at the given UI scale (call again when the scale changes).
void renderer_load_fonts(float scale);
void renderer_unload_fonts(void);
int  renderer_font_size(FontId id);   // pixel size for the current scale

Clay_Dimensions renderer_measure_text(Clay_StringSlice text, Clay_TextElementConfig *config, void *userData);
void renderer_draw(Clay_RenderCommandArray commands);
// Sets the embedded application icon on the window.
void renderer_set_window_icon(void);

#endif
