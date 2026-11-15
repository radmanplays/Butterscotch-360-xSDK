#include <math.h>
#include <stdio.h>
#include <string.h>

#include "x360_input.h"

#include "runner.h"
#include "runner_gamepad.h"

#include "xsdk/kernel.h"

enum {
    // The console has four controller slots, one per signed-in user.
    X360_PAD_SLOTS = 4,
    // An analog stick's full scale. The kernel reports -32768..32767; 32768 maps both ends to
    // -1.0..~1.0 and the clamp below makes the positive end exact.
    X360_STICK_FULL_SCALE = 32768,
};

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

void X360Input_poll(Runner *runner) {
    if (runner == NULL || runner->gamepads == NULL)
        return;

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
            continue;
        }

        slot->jid = slot_index;
        strncpy(slot->description, "Xbox 360 Controller", sizeof(slot->description) - 1);
        slot->description[sizeof(slot->description) - 1] = '\0';
        {
            char guid[sizeof(slot->guid)];
            snprintf(guid, sizeof(guid), "xbox360-%d", (int) (slot_index + 1));
            strncpy(slot->guid, guid, sizeof(slot->guid) - 1);
            slot->guid[sizeof(slot->guid) - 1] = '\0';
        }

        map_buttons(slot, &state.gamepad);

        for (int32_t button = 0; button < GP_BUTTON_COUNT; button++) {
            const bool was_down = slot->buttonDownPrev[button];
            if (slot->buttonDown[button] && !was_down) slot->buttonPressed[button] = true;
            if (!slot->buttonDown[button] && was_down) slot->buttonReleased[button] = true;
        }

        connected++;
    }

    runner->gamepads->connectedCount = connected;
}
