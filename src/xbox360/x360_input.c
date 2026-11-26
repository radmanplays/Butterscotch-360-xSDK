#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "x360_input.h"

#include "json_reader.h"
#include "platformdefs.h"
#include "runner.h"
#include "runner_gamepad.h"
#include "runner_keyboard.h"
#include "runner_mouse.h"

#include "xsdk/kernel.h"

enum {
    // The console has four controller slots, one per signed-in user.
    X360_PAD_SLOTS = 4,
    // An analog stick's full scale. The kernel reports -32768..32767; 32768 maps both ends to
    // -1.0..~1.0 and the clamp below makes the positive end exact.
    X360_STICK_FULL_SCALE = 32768,
    // A button may be bound to several GML keys (confirm is Z or Enter in many 2D titles).
    X360_MAP_MAX_KEYS = 4,
    // Mapping sources above the real buttons are the left stick's four directions, so a direction can
    // be driven by either the d-pad or the stick.
    X360_SRC_LSTICK_UP = GP_BUTTON_COUNT,
    X360_SRC_LSTICK_DOWN,
    X360_SRC_LSTICK_LEFT,
    X360_SRC_LSTICK_RIGHT,
    X360_SRC_COUNT
};

// ===[ Controller -> keyboard/mouse mapping ]===
//
// The console has no keyboard and no mouse. Many 2D GameMaker titles read keyboard_check() and
// mouse_check_button() instead of the gamepad API (Undertale's menus are the common example), so this
// backend can translate controller 1 into those GML inputs. The mapping is a compiled-in default
// overridden by an optional CONFIG.JSN beside the .xex, and the effective mapping is logged once at
// startup, so translating the pad is never silent.

// Names accepted for a mapping source (a controller button or a stick direction). A bare number is
// also accepted and means the GameMaker gamepad button index (the GP_* order in runner_gamepad.h).
static const char *const x360SourceNames[X360_SRC_COUNT] = {
    "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "BACK", "START",
    "LS", "RS", "UP", "DOWN", "LEFT", "RIGHT", "GUIDE",
    "LSTICK_UP", "LSTICK_DOWN", "LSTICK_LEFT", "LSTICK_RIGHT",
};

// A compiled-in default aimed at the 2D titles that read the keyboard: the d-pad and left stick move,
// A confirms (Z or Enter), B cancels (X or Shift), X opens the menu (C or Ctrl), Start confirms and
// Back cancels. Debug-only keys (F-keys, PageUp/PageDown) are deliberately not bound.
typedef struct {
    int source;
    int32_t keys[X360_MAP_MAX_KEYS];
    int keyCount;
} X360DefaultMapping;

static const X360DefaultMapping x360DefaultMappings[] = {
    { 12, { VK_UP }, 1 },                          // d-pad up
    { 13, { VK_DOWN }, 1 },                        // d-pad down
    { 14, { VK_LEFT }, 1 },                        // d-pad left
    { 15, { VK_RIGHT }, 1 },                       // d-pad right
    { X360_SRC_LSTICK_UP, { VK_UP }, 1 },
    { X360_SRC_LSTICK_DOWN, { VK_DOWN }, 1 },
    { X360_SRC_LSTICK_LEFT, { VK_LEFT }, 1 },
    { X360_SRC_LSTICK_RIGHT, { VK_RIGHT }, 1 },
    { 0, { 'Z', VK_ENTER }, 2 },                   // A: confirm
    { 1, { 'X', VK_SHIFT }, 2 },                   // B: cancel
    { 2, { 'C', VK_CONTROL }, 2 },                 // X: menu
    { 9, { VK_ENTER }, 1 },                        // Start: confirm
    { 8, { VK_ESCAPE }, 1 },                       // Back: cancel
};

typedef struct {
    int32_t gmlKeys[X360_MAP_MAX_KEYS];
    int keyCount;
} X360KeyMapping;

typedef struct {
    bool loaded;
    // Controller -> keyboard
    bool keyboardEnabled;
    // True when CONFIG.JSN explicitly asked for keyboard emulation; such an override wins over
    // automatic gamepad detection.
    bool keyboardExplicit;
    X360KeyMapping keyMap[X360_SRC_COUNT];
    float stickThreshold;
    // Controller -> mouse
    bool mouseEnabled;
    float mouseSpeed;      // window pixels per second at full stick deflection
    int mouseAxisX;        // index into GamepadSlot.axisValue: 0/1 left stick, 2/3 right stick
    int mouseAxisY;
    float mouseDeadzone;
    int mouseLeftSource;   // -1 for none
    int mouseRightSource;
    int mouseMiddleSource;
    int mouseWheelUpSource;
    int mouseWheelDownSource;
    // Edge state per source, so a held button does not repeat.
    bool prevSrcDown[X360_SRC_COUNT];
    // Cursor in window pixels (the space platformGetMousePos reports in).
    double cursorX;
    double cursorY;
    bool cursorInit;
} X360InputMap;

static X360InputMap s_map;

// Last rumble strength pushed to each controller, so a repeated request is not re-sent every frame.
static float s_lastVibration[X360_PAD_SLOTS][2];
static bool s_vibrationSent[X360_PAD_SLOTS];

static bool x360NameEquals(const char *a, const char *b) {
    if (a == NULL || b == NULL) return false;
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'a' && ca <= 'z') ca = (char) (ca - 'a' + 'A');
        if (cb >= 'a' && cb <= 'z') cb = (char) (cb - 'a' + 'A');
        if (ca != cb) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int x360ParseInt(const char *s, int fallback) {
    if (s == NULL || *s == '\0') return fallback;
    char *end = NULL;
    long value = strtol(s, &end, 10);
    if (end == s || *end != '\0') return fallback;
    return (int) value;
}

static int x360SourceFromName(const char *name) {
    if (name == NULL || *name == '\0') return -1;
    for (int i = 0; i < X360_SRC_COUNT; i++) {
        if (x360NameEquals(name, x360SourceNames[i])) return i;
    }
    static const struct { const char *name; int source; } aliases[] = {
        { "DPAD_UP", 12 }, { "DPAD_DOWN", 13 }, { "DPAD_LEFT", 14 }, { "DPAD_RIGHT", 15 },
        { "DUP", 12 }, { "DDOWN", 13 }, { "DLEFT", 14 }, { "DRIGHT", 15 },
        { "LSTICKUP", 17 }, { "LSTICKDOWN", 18 }, { "LSTICKLEFT", 19 }, { "LSTICKRIGHT", 20 },
        { "LEFTSTICK_UP", 17 }, { "LEFTSTICK_DOWN", 18 }, { "LEFTSTICK_LEFT", 19 }, { "LEFTSTICK_RIGHT", 20 },
        { "SELECT", 8 }, { "HOME", 16 }, { "GUIDE", 16 },
    };
    for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
        if (x360NameEquals(name, aliases[i].name)) return aliases[i].source;
    }
    // A bare number is the GameMaker gamepad button index (GP_* order).
    const int numeric = x360ParseInt(name, -1);
    if (numeric >= 0 && numeric < GP_BUTTON_COUNT) return numeric;
    return -1;
}

static int32_t x360GmlKeyFromName(const char *name) {
    if (name == NULL || *name == '\0') return -1;
    // A single character is its ASCII code (GML reports letters upper-case).
    if (name[1] == '\0') {
        unsigned char c = (unsigned char) name[0];
        if (c >= 'a' && c <= 'z') c = (unsigned char) (c - 'a' + 'A');
        return (int32_t) c;
    }
    static const struct { const char *name; int32_t key; } named[] = {
        { "NONE", VK_NOKEY }, { "ANY", VK_ANYKEY },
        { "BACKSPACE", VK_BACKSPACE }, { "TAB", VK_TAB },
        { "ENTER", VK_ENTER }, { "RETURN", VK_ENTER },
        { "SHIFT", VK_SHIFT }, { "CONTROL", VK_CONTROL }, { "CTRL", VK_CONTROL }, { "ALT", VK_ALT },
        { "ESCAPE", VK_ESCAPE }, { "ESC", VK_ESCAPE }, { "SPACE", VK_SPACE },
        { "PAGEUP", VK_PAGEUP }, { "PAGEDOWN", VK_PAGEDOWN }, { "END", VK_END }, { "HOME", VK_HOME },
        { "LEFT", VK_LEFT }, { "UP", VK_UP }, { "RIGHT", VK_RIGHT }, { "DOWN", VK_DOWN },
        { "INSERT", VK_INSERT }, { "DELETE", VK_DELETE },
        { "F1", VK_F1 }, { "F2", VK_F2 }, { "F3", VK_F3 }, { "F4", VK_F4 },
        { "F5", VK_F5 }, { "F6", VK_F6 }, { "F7", VK_F7 }, { "F8", VK_F8 },
        { "F9", VK_F9 }, { "F10", VK_F10 }, { "F11", VK_F11 }, { "F12", VK_F12 },
    };
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
        if (x360NameEquals(name, named[i].name)) return named[i].key;
    }
    // A decimal number is the raw GML key code.
    const int numeric = x360ParseInt(name, -1);
    if (numeric >= 0 && numeric <= 255) return numeric;
    return -1;
}

static int32_t x360GmlKeyFromValue(JsonValue *value) {
    if (value == NULL) return -1;
    if (JsonReader_isNumber(value)) {
        const int64_t n = JsonReader_getInt(value);
        if (n < 0 || n > 255) return -1;
        return (int32_t) n;
    }
    if (JsonReader_isString(value)) return x360GmlKeyFromName(JsonReader_getString(value));
    return -1;
}

static int x360SourceFromValue(JsonValue *value) {
    if (value == NULL || JsonReader_isNull(value)) return -1;
    if (JsonReader_isNumber(value)) {
        const int64_t n = JsonReader_getInt(value);
        if (n < 0 || n >= GP_BUTTON_COUNT) return -1;
        return (int) n;
    }
    if (JsonReader_isString(value)) return x360SourceFromName(JsonReader_getString(value));
    return -1;
}

// A title that reads the gamepad API already gets the controller through the native gamepad
// state. Feeding the same button presses into the GML keyboard as well makes games that check both
// act twice on one press (Undertale skips menu entries that way). Detect that from the strings the
// data.win references and from script names, before the first frame is drawn.
static bool x360TitleUsesGamepad(const DataWin *dw) {
    if (dw == NULL) return false;
    static const char *const builtins[] = {
        "gamepad_is_connected", "gamepad_get_device_count", "gamepad_button_check",
        "gamepad_button_check_pressed", "gamepad_button_check_released",
        "gamepad_button_value", "gamepad_axis_value", "gamepad_get_description",
        "gamepad_get_guid", "gamepad_is_supported", "gamepad_set_vibration",
        "gamepad_get_button_threshold", "gamepad_set_button_threshold",
        "gamepad_get_axis_deadzone", "gamepad_set_axis_deadzone",
        "gamepad_axis_count", "gamepad_button_count", "gamepad_hat_count",
        "gamepad_hat_value"
    };
    for (uint32_t i = 0; i < dw->strg.count; i++) {
        const char *s = dw->strg.strings[i];
        if (s == NULL) continue;
        for (size_t b = 0; b < sizeof(builtins) / sizeof(builtins[0]); b++) {
            if (strcmp(s, builtins[b]) == 0) return true;
        }
        // User wrappers such as gamepad_button_check_any are not engine builtins but are just as
        // clear a sign that the title handles the controller itself.
        if (strncmp(s, "gamepad_", 8) == 0 && strchr(s, ' ') == NULL) return true;
    }
    for (uint32_t i = 0; i < dw->code.count; i++) {
        const char *name = dw->code.entries[i].name;
        if (name != NULL && strstr(name, "gamepad") != NULL) return true;
    }
    for (uint32_t i = 0; i < dw->func.functionCount; i++) {
        const char *name = dw->func.functions[i].name;
        if (name != NULL && strstr(name, "gamepad") != NULL) return true;
    }
    return false;
}

static void x360ApplyDefaultKeyboard(void) {
    s_map.keyboardEnabled = true;
    s_map.keyboardExplicit = false;
    s_map.stickThreshold = 0.5f;
    for (int i = 0; i < X360_SRC_COUNT; i++) s_map.keyMap[i].keyCount = 0;
    for (size_t i = 0; i < sizeof(x360DefaultMappings) / sizeof(x360DefaultMappings[0]); i++) {
        const X360DefaultMapping *d = &x360DefaultMappings[i];
        X360KeyMapping *m = &s_map.keyMap[d->source];
        m->keyCount = d->keyCount;
        for (int k = 0; k < d->keyCount; k++) m->gmlKeys[k] = d->keys[k];
    }
}

static void x360ApplyDefaultMouse(void) {
    // Off by default: translating the pad into mouse clicks changes how a title behaves, so it is an
    // explicit opt-in. The keyboard mapping is the compatibility fix and is on by default.
    s_map.mouseEnabled = false;
    s_map.mouseSpeed = 900.0f;
    s_map.mouseAxisX = 2;      // right stick horizontal
    s_map.mouseAxisY = 3;      // right stick vertical
    s_map.mouseDeadzone = 0.2f;
    s_map.mouseLeftSource = 7;   // RT
    s_map.mouseRightSource = 6;  // LT
    s_map.mouseMiddleSource = -1;
    s_map.mouseWheelUpSource = 5;   // RB
    s_map.mouseWheelDownSource = 4; // LB
}

static void x360ParseKeyboardMapping(JsonValue *kb) {
    if (kb == NULL) return;
    if (JsonReader_isBool(kb)) {
        s_map.keyboardEnabled = JsonReader_getBool(kb);
        s_map.keyboardExplicit = true;
        return;
    }
    if (!JsonReader_isObject(kb)) return;

    JsonValue *enabled = JsonReader_getJsonValueByKey(kb, "enabled");
    if (enabled != NULL && JsonReader_isBool(enabled)) {
        s_map.keyboardEnabled = JsonReader_getBool(enabled);
        s_map.keyboardExplicit = true;
    }

    JsonValue *threshold = JsonReader_getJsonValueByKey(kb, "stickThreshold");
    if (threshold != NULL && JsonReader_isNumber(threshold)) {
        double t = JsonReader_getDouble(threshold);
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        s_map.stickThreshold = (float) t;
    }

    JsonValue *map = JsonReader_getJsonValueByKey(kb, "map");
    if (map == NULL || !JsonReader_isObject(map)) return;

    const int count = JsonReader_objectLength(map);
    for (int i = 0; i < count; i++) {
        const char *srcName = JsonReader_getJsonKeyByIndex(map, i);
        JsonValue *value = JsonReader_getJsonValueByIndex(map, i);
        const int source = x360SourceFromName(srcName);
        if (source < 0) {
            logWarn("xbox360: CONFIG.JSN keyboardMapping names an unknown button '%s'; ignored\n",
                srcName != NULL ? srcName : "?");
            continue;
        }
        X360KeyMapping *m = &s_map.keyMap[source];
        m->keyCount = 0;
        if (value == NULL || JsonReader_isNull(value)) continue; // an explicit null clears the binding

        if (JsonReader_isArray(value)) {
            const int len = JsonReader_arrayLength(value);
            for (int a = 0; a < len && m->keyCount < X360_MAP_MAX_KEYS; a++) {
                const int32_t key = x360GmlKeyFromValue(JsonReader_getArrayElement(value, a));
                if (key >= 0) m->gmlKeys[m->keyCount++] = key;
                else logWarn("xbox360: CONFIG.JSN keyboardMapping '%s' has an unknown key; ignored\n", srcName);
            }
        } else {
            const int32_t key = x360GmlKeyFromValue(value);
            if (key >= 0) m->gmlKeys[m->keyCount++] = key;
            else logWarn("xbox360: CONFIG.JSN keyboardMapping '%s' has an unknown key; ignored\n", srcName);
        }
    }
}

static void x360ParseMouseMapping(JsonValue *mm) {
    if (mm == NULL) return;
    if (JsonReader_isBool(mm)) {
        s_map.mouseEnabled = JsonReader_getBool(mm);
        return;
    }
    if (!JsonReader_isObject(mm)) return;

    JsonValue *enabled = JsonReader_getJsonValueByKey(mm, "enabled");
    if (enabled != NULL && JsonReader_isBool(enabled)) s_map.mouseEnabled = JsonReader_getBool(enabled);

    JsonValue *speed = JsonReader_getJsonValueByKey(mm, "speed");
    if (speed != NULL && JsonReader_isNumber(speed)) {
        double v = JsonReader_getDouble(speed);
        if (v < 0.0) v = 0.0;
        if (v > 4000.0) v = 4000.0;
        s_map.mouseSpeed = (float) v;
    }

    JsonValue *stick = JsonReader_getJsonValueByKey(mm, "stick");
    if (stick != NULL && JsonReader_isString(stick)) {
        const char *s = JsonReader_getString(stick);
        if (x360NameEquals(s, "LEFT") || x360NameEquals(s, "L")) {
            s_map.mouseAxisX = 0;
            s_map.mouseAxisY = 1;
        } else if (x360NameEquals(s, "RIGHT") || x360NameEquals(s, "R")) {
            s_map.mouseAxisX = 2;
            s_map.mouseAxisY = 3;
        } else {
            logWarn("xbox360: CONFIG.JSN mouseMapping 'stick' must be LEFT or RIGHT; using RIGHT\n");
        }
    }

    JsonValue *deadzone = JsonReader_getJsonValueByKey(mm, "deadzone");
    if (deadzone != NULL && JsonReader_isNumber(deadzone)) {
        double d = JsonReader_getDouble(deadzone);
        if (d < 0.0) d = 0.0;
        if (d > 0.9) d = 0.9;
        s_map.mouseDeadzone = (float) d;
    }

    static const struct { const char *key; int *out; } buttons[] = {
        { "left", &s_map.mouseLeftSource },
        { "right", &s_map.mouseRightSource },
        { "middle", &s_map.mouseMiddleSource },
        { "wheelUp", &s_map.mouseWheelUpSource },
        { "wheelDown", &s_map.mouseWheelDownSource },
    };
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        JsonValue *v = JsonReader_getJsonValueByKey(mm, buttons[i].key);
        if (v == NULL) continue;
        if (JsonReader_isNull(v) || (JsonReader_isBool(v) && !JsonReader_getBool(v))) {
            *buttons[i].out = -1;
            continue;
        }
        const int source = x360SourceFromValue(v);
        if (source < 0) {
            logWarn("xbox360: CONFIG.JSN mouseMapping '%s' names an unknown button; ignored\n", buttons[i].key);
            continue;
        }
        *buttons[i].out = source;
    }
}

static void x360LogMapping(void) {
    logInfo("xbox360: controller->keyboard mapping %s\n", s_map.keyboardEnabled ? "enabled" : "disabled");
    if (s_map.keyboardEnabled) {
        for (int src = 0; src < X360_SRC_COUNT; src++) {
            const X360KeyMapping *m = &s_map.keyMap[src];
            if (m->keyCount == 0) continue;
            char keys[64];
            keys[0] = '\0';
            for (int k = 0; k < m->keyCount; k++) {
                char one[8];
                snprintf(one, sizeof(one), "%s%d", k > 0 ? "," : "", (int) m->gmlKeys[k]);
                strncat(keys, one, sizeof(keys) - strlen(keys) - 1);
            }
            logInfo("xbox360:   %s -> GML key%s %s\n",
                x360SourceNames[src], m->keyCount == 1 ? "" : "s", keys);
        }
    }
    logInfo("xbox360: controller->mouse mapping %s\n", s_map.mouseEnabled ? "enabled" : "disabled");
    if (s_map.mouseEnabled) {
        logInfo("xbox360:   stick %s, speed %.0f px/s, left=%s right=%s middle=%s wheelUp=%s wheelDown=%s\n",
            s_map.mouseAxisX == 0 ? "left" : "right", (double) s_map.mouseSpeed,
            s_map.mouseLeftSource >= 0 ? x360SourceNames[s_map.mouseLeftSource] : "none",
            s_map.mouseRightSource >= 0 ? x360SourceNames[s_map.mouseRightSource] : "none",
            s_map.mouseMiddleSource >= 0 ? x360SourceNames[s_map.mouseMiddleSource] : "none",
            s_map.mouseWheelUpSource >= 0 ? x360SourceNames[s_map.mouseWheelUpSource] : "none",
            s_map.mouseWheelDownSource >= 0 ? x360SourceNames[s_map.mouseWheelDownSource] : "none");
    }
}

static void x360InputLoadConfig(Runner *runner) {
    s_map.loaded = true;
    x360ApplyDefaultKeyboard();
    x360ApplyDefaultMouse();
    // Default the emulation off for titles that use the native gamepad API; an explicit
    // CONFIG.JSN setting below still overrides this.
    if (runner != NULL && x360TitleUsesGamepad(runner->dataWin)) {
        s_map.keyboardEnabled = false;
        logInfo("xbox360: title uses the gamepad API; keyboard emulation off by default\n");
    }
    memset(s_map.prevSrcDown, 0, sizeof(s_map.prevSrcDown));
    s_map.cursorInit = false;

    if (runner != NULL && runner->fileSystem != NULL && runner->fileSystem->vtable != NULL
        && runner->fileSystem->vtable->readFileText != NULL) {
        FileSystem *fs = runner->fileSystem;
        char *text = fs->vtable->readFileText(fs, "CONFIG.JSN");
        if (text != NULL) {
            JsonValue *root = JsonReader_parse(text);
            if (root != NULL) {
                x360ParseKeyboardMapping(JsonReader_getJsonValueByKey(root, "keyboardMapping"));
                x360ParseMouseMapping(JsonReader_getJsonValueByKey(root, "mouseMapping"));
                JsonReader_free(root);
            } else {
                logWarn("xbox360: CONFIG.JSN is not valid JSON; using the default controller mapping\n");
            }
            free(text);
        }
    }

    x360LogMapping();
}

// ===[ Gamepad polling ]===

// Maps the kernel's button bits to the GameMaker gamepad button order in runner_gamepad.h.
// Xbox 360 layout: A/B/X/Y, LB/RB, LT/RT, Back/Start, stick clicks, d-pad.
static void map_buttons(GamepadSlot *slot, const INPUT_GAMEPAD *pad) {
    if (pad->buttons & INPUT_GAMEPAD_A) slot->buttonDown[0] = true;  // GP_FACE1
    if (pad->buttons & INPUT_GAMEPAD_B) slot->buttonDown[1] = true;  // GP_FACE2
    if (pad->buttons & INPUT_GAMEPAD_X) slot->buttonDown[2] = true;  // GP_FACE3
    if (pad->buttons & INPUT_GAMEPAD_Y) slot->buttonDown[3] = true;  // GP_FACE4

    if (pad->buttons & INPUT_GAMEPAD_LEFT_SHOULDER) slot->buttonDown[4] = true;   // GP_SHOULDERL
    if (pad->buttons & INPUT_GAMEPAD_RIGHT_SHOULDER) slot->buttonDown[5] = true;  // GP_SHOULDERR

    // Triggers are analog. GameMaker exposes them both as button values and, past the runner's
    // trigger threshold, as digital buttons.
    const float left_trigger = (float) pad->left_trigger / 255.0f;
    const float right_trigger = (float) pad->right_trigger / 255.0f;
    slot->buttonValue[6] = left_trigger;   // GP_SHOULDERLB
    slot->buttonValue[7] = right_trigger;  // GP_SHOULDERRB
    if (left_trigger >= slot->triggerThreshold) slot->buttonDown[6] = true;
    if (right_trigger >= slot->triggerThreshold) slot->buttonDown[7] = true;

    if (pad->buttons & INPUT_GAMEPAD_BACK) slot->buttonDown[8] = true;          // GP_SELECT
    if (pad->buttons & INPUT_GAMEPAD_START) slot->buttonDown[9] = true;         // GP_START
    if (pad->buttons & INPUT_GAMEPAD_LEFT_THUMB) slot->buttonDown[10] = true;   // GP_STICKL
    if (pad->buttons & INPUT_GAMEPAD_RIGHT_THUMB) slot->buttonDown[11] = true;  // GP_STICKR

    if (pad->buttons & INPUT_GAMEPAD_DPAD_UP) slot->buttonDown[12] = true;      // GP_PADU
    if (pad->buttons & INPUT_GAMEPAD_DPAD_DOWN) slot->buttonDown[13] = true;    // GP_PADD
    if (pad->buttons & INPUT_GAMEPAD_DPAD_LEFT) slot->buttonDown[14] = true;    // GP_PADL
    if (pad->buttons & INPUT_GAMEPAD_DPAD_RIGHT) slot->buttonDown[15] = true;   // GP_PADR

    if (pad->buttons & INPUT_GAMEPAD_GUIDE) slot->buttonDown[16] = true;        // GP_HOME

    // GameMaker reports +y downwards; the kernel reports the stick's +y upwards.
    float lx = (float) pad->thumb_lx / (float) X360_STICK_FULL_SCALE;
    float ly = (float) pad->thumb_ly / (float) X360_STICK_FULL_SCALE;
    float rx = (float) pad->thumb_rx / (float) X360_STICK_FULL_SCALE;
    float ry = (float) pad->thumb_ry / (float) X360_STICK_FULL_SCALE;
    slot->axisValue[0] = fmaxf(-1.0f, fminf(1.0f, lx));
    slot->axisValue[1] = fmaxf(-1.0f, fminf(1.0f, -ly));
    slot->axisValue[2] = fmaxf(-1.0f, fminf(1.0f, rx));
    slot->axisValue[3] = fmaxf(-1.0f, fminf(1.0f, -ry));
}

// Pushes a slot's requested rumble to the hardware when it changed since the last successful send.
static void x360PushVibration(int32_t slot_index, const GamepadSlot *slot) {
    if (!slot->connected) {
        s_vibrationSent[slot_index] = false;
        return;
    }
    const float left = slot->vibrationLeft;
    const float right = slot->vibrationRight;
    if (s_vibrationSent[slot_index]
        && s_lastVibration[slot_index][0] == left && s_lastVibration[slot_index][1] == right) {
        return;
    }

    INPUT_VIBRATION vibration;
    vibration.left_motor_speed = (uint16_t) (left * 65535.0f + 0.5f);
    vibration.right_motor_speed = (uint16_t) (right * 65535.0f + 0.5f);
    const uint32_t result = XamInputSetState((uint32_t) slot_index, 0, &vibration);
    if (result != ERROR_SUCCESS) {
        static bool warned = false;
        if (!warned) {
            logWarn("xbox360: XamInputSetState failed: 0x%08X (rumble unavailable)\n", (unsigned) result);
            warned = true;
        }
        return;
    }
    s_lastVibration[slot_index][0] = left;
    s_lastVibration[slot_index][1] = right;
    s_vibrationSent[slot_index] = true;
}

static float x360ApplyDeadzone(float value, float deadzone) {
    const float magnitude = fabsf(value);
    if (deadzone <= 0.0f || magnitude <= deadzone) return 0.0f;
    const float sign = (value >= 0.0f) ? 1.0f : -1.0f;
    return sign * ((magnitude - deadzone) / (1.0f - deadzone));
}

// Translates controller 1 into the GML keyboard/mouse state the mapping describes.
static void x360ApplyMapping(Runner *runner) {
    const GamepadSlot *slot = &runner->gamepads->slots[0];

    bool srcDown[X360_SRC_COUNT];
    memset(srcDown, 0, sizeof(srcDown));
    if (slot->connected) {
        for (int b = 0; b < GP_BUTTON_COUNT; b++) srcDown[b] = slot->buttonDown[b];
        const float threshold = s_map.stickThreshold;
        if (threshold > 0.0f) {
            const float lx = slot->axisValue[0];
            const float ly = slot->axisValue[1];
            if (ly <= -threshold) srcDown[X360_SRC_LSTICK_UP] = true;
            if (ly >= threshold) srcDown[X360_SRC_LSTICK_DOWN] = true;
            if (lx <= -threshold) srcDown[X360_SRC_LSTICK_LEFT] = true;
            if (lx >= threshold) srcDown[X360_SRC_LSTICK_RIGHT] = true;
        }
    }

    for (int src = 0; src < X360_SRC_COUNT; src++) {
        const bool down = srcDown[src];
        const bool was = s_map.prevSrcDown[src];
        const bool pressed = down && !was;
        const bool released = !down && was;

        if (s_map.keyboardEnabled && runner->keyboard != NULL) {
            const X360KeyMapping *m = &s_map.keyMap[src];
            for (int k = 0; k < m->keyCount; k++) {
                if (pressed) RunnerKeyboard_onKeyDown(runner->keyboard, m->gmlKeys[k]);
                else if (released) RunnerKeyboard_onKeyUp(runner->keyboard, m->gmlKeys[k]);
            }
        }

        if (s_map.mouseEnabled && runner->mouse != NULL) {
            if (src == s_map.mouseLeftSource) {
                if (pressed) RunnerMouse_onButtonDown(runner->mouse, GML_MB_LEFT);
                else if (released) RunnerMouse_onButtonUp(runner->mouse, GML_MB_LEFT);
            }
            if (src == s_map.mouseRightSource) {
                if (pressed) RunnerMouse_onButtonDown(runner->mouse, GML_MB_RIGHT);
                else if (released) RunnerMouse_onButtonUp(runner->mouse, GML_MB_RIGHT);
            }
            if (src == s_map.mouseMiddleSource) {
                if (pressed) RunnerMouse_onButtonDown(runner->mouse, GML_MB_MIDDLE);
                else if (released) RunnerMouse_onButtonUp(runner->mouse, GML_MB_MIDDLE);
            }
            if (src == s_map.mouseWheelUpSource && pressed) RunnerMouse_onWheel(runner->mouse, 1.0);
            if (src == s_map.mouseWheelDownSource && pressed) RunnerMouse_onWheel(runner->mouse, -1.0);
        }

        s_map.prevSrcDown[src] = down;
    }

    if (s_map.mouseEnabled) {
        int32_t windowW = 0;
        int32_t windowH = 0;
        if (!platformGetScaledWindowSize(&windowW, &windowH) || windowW <= 0 || windowH <= 0) return;

        if (!s_map.cursorInit) {
            s_map.cursorX = windowW / 2.0;
            s_map.cursorY = windowH / 2.0;
            s_map.cursorInit = true;
        }

        const float ax = x360ApplyDeadzone(slot->axisValue[s_map.mouseAxisX], s_map.mouseDeadzone);
        const float ay = x360ApplyDeadzone(slot->axisValue[s_map.mouseAxisY], s_map.mouseDeadzone);

        double seconds = (double) runner->deltaTime / 1000000.0;
        // A stalled or first frame must not teleport the cursor; fall back to a nominal 60 Hz step.
        if (seconds <= 0.0 || seconds > 0.25) seconds = 1.0 / 60.0;

        s_map.cursorX += (double) ax * (double) s_map.mouseSpeed * seconds;
        s_map.cursorY += (double) ay * (double) s_map.mouseSpeed * seconds;
        if (s_map.cursorX < 0.0) s_map.cursorX = 0.0;
        if (s_map.cursorX > windowW - 1) s_map.cursorX = windowW - 1;
        if (s_map.cursorY < 0.0) s_map.cursorY = 0.0;
        if (s_map.cursorY > windowH - 1) s_map.cursorY = windowH - 1;
    }
}

void X360Input_poll(Runner *runner) {
    if (runner == NULL || runner->gamepads == NULL)
        return;

    if (!s_map.loaded) x360InputLoadConfig(runner);

    // This backend drives the rumble motors through XamInputSetState.
    runner->gamepads->rumbleSupported = true;

    int32_t connected = 0;
    for (int32_t slot_index = 0; slot_index < X360_PAD_SLOTS; slot_index++) {
        GamepadSlot *slot = &runner->gamepads->slots[slot_index];

        memcpy(slot->buttonDownPrev, slot->buttonDown, sizeof(slot->buttonDown));
        memset(slot->buttonDown, 0, sizeof(slot->buttonDown));
        memset(slot->buttonPressed, 0, sizeof(slot->buttonPressed));
        memset(slot->buttonReleased, 0, sizeof(slot->buttonReleased));
        memset(slot->buttonValue, 0, sizeof(slot->buttonValue));
        memset(slot->axisValue, 0, sizeof(slot->axisValue));

        INPUT_STATE state;
        memset(&state, 0, sizeof(state));
        const uint32_t result = XamInputGetState((uint32_t) slot_index, 0, &state);
        const bool is_connected = (result == ERROR_SUCCESS);
        slot->connected = is_connected;

        if (!is_connected) {
            slot->jid = -1;
            slot->description[0] = '\0';
            slot->guid[0] = '\0';
            x360PushVibration(slot_index, slot);
            continue;
        }

        slot->jid = slot_index;
        strncpy(slot->description, "Xbox 360 Controller", sizeof(slot->description) - 1);
        slot->description[sizeof(slot->description) - 1] = '\0';
        // snprintf writes into the slot's own buffer, so it is always NUL-terminated and there is
        // no truncated copy for the compiler to warn about.
        snprintf(slot->guid, sizeof(slot->guid), "xbox360-%d", (int) (slot_index + 1));

        map_buttons(slot, &state.gamepad);

        for (int32_t button = 0; button < GP_BUTTON_COUNT; button++) {
            const bool was_down = slot->buttonDownPrev[button];
            if (slot->buttonDown[button] && !was_down) slot->buttonPressed[button] = true;
            if (!slot->buttonDown[button] && was_down) slot->buttonReleased[button] = true;
        }

        x360PushVibration(slot_index, slot);

        connected++;
    }

    runner->gamepads->connectedCount = connected;

    if (runner->keyboard != NULL || runner->mouse != NULL) {
        // Some titles call the gamepad API only from a script the static scan cannot name.
        // Turn the keyboard translation off as soon as such a call is seen, unless CONFIG.JSN
        // explicitly asked to keep it.
        if (!s_map.keyboardExplicit && s_map.keyboardEnabled && runner->gamepads->apiUseCount > 0) {
            s_map.keyboardEnabled = false;
            x360LogMapping();
        }
        x360ApplyMapping(runner);
    }
}

void X360Input_getMousePos(double *xPos, double *yPos) {
    // Without the mapping there is no mouse; report a fixed position rather than inventing movement.
    if (xPos != NULL) *xPos = s_map.mouseEnabled ? s_map.cursorX : 0.0;
    if (yPos != NULL) *yPos = s_map.mouseEnabled ? s_map.cursorY : 0.0;
}
