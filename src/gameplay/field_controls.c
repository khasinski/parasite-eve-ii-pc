/* SPDX-License-Identifier: MPL-2.0
 * Adapted from the PE2 PS5 direct-stick adapter. This Source Code Form is
 * subject to the terms of the Mozilla Public License, v. 2.0. If a copy of
 * the MPL was not distributed with this file, you can obtain one at
 * https://mozilla.org/MPL/2.0/.
 *
 * Convert screen directions to the existing walk/run input in normal field play.
 * The actor still handles movement speed, animation, collision and action state. */
#include "port/field_controls.h"
#include <psyz.h>
#undef STATIC_ASSERT
#include "common.h"
#include "gameplay/area_entry.h"
#include "gameplay/player_actor.h"
#include "main/display.h"
#include "main/game_debug.h"
#include "main/gfx.h"
#include "main/mc.h"
#include "main/pad.h"
#include "main/session.h"
#include "main/wipsys.h"
#include "../main/pad.h"
#include <libgte.h>
#include <math.h>

enum {
    DIRECTIONS = PAD_BUTTON_UP | PAD_BUTTON_DOWN | PAD_BUTTON_LEFT | PAD_BUTTON_RIGHT,
    NEUTRAL_MIN = 0x5a, NEUTRAL_MAX = 0xa0,
    FULL_AXIS = 127, RUN_PERCENT = 85
};

static int fieldAcceptsMovement(const Task* task)
{
    if (!peScreenRelativeMovement() || !task || task != gPlayerActorTasks[PLAYER_ACTOR_TASK_PLAYER] ||
        !task->work || !task->extra.tmd || !task->extra.tmd->coords || !gGameSession || !gGameDebugState)
        return 0;

    const GameActor* actor = task->work;
    return actor->mode == GAME_ACTOR_MODE_NORMAL && actor->state == 0 && !actor->movementInputDisabled &&
        !(peFieldInputSuppression() & DIRECTIONS) && !gPadStates[0].inputBlockPolls &&
        (unsigned)gMcSaveData[MEMORY_CARD_SAVE_LIVE].state.buttonLayout <= MEMORY_CARD_OPTION_BUTTON_LAYOUT_C &&
        gGameSession->location.stage >= 1 && gGameSession->location.stage <= 5 &&
        gGameSession->location.area && gGameSession->location.roomState && gGameSession->location.view &&
        !gGameSession->eventState && !gGameSession->cutsceneHold && !gGameSession->uiOpen &&
        !gGameSession->viewDirty && !gGameSession->deathVariant &&
        gDisplayState.demoScene == DISPLAY_DEMO_NONE && gDisplayState.pendingMode == DISPLAY_MODE_NONE &&
        !gGameDebugState->inputOverrideMode && gPlayerStatus.hp > 0 &&
        !(gPlayerStatus.statusFlags & PLAYER_STATUS_CONFUSION);
}

/* Invert the projection of ground-plane motion at the actor's feet. With a
 * perspective camera the same world heading projects differently near the
 * edge of the frame than it does at the center. */
static int screenYaw(const GfxCoord* root, int x, int y, s16* yaw)
{
    const MATRIX* view = &gGfxViewRotCoord.coord;
    double position[3], camera[3];
    for (int i = 0; i < 3; ++i)
        position[i] = (double)root->coord.t[i] + gGfxViewCoord.coord.t[i];
    for (int i = 0; i < 3; ++i)
        camera[i] = view->m[i][0] * position[0] + view->m[i][1] * position[1] +
                    view->m[i][2] * position[2] + 4096.0 * gGfxViewOffsetCoord.coord.t[i];

    double a = view->m[0][0], b = view->m[0][2];
    double c = view->m[1][0], d = view->m[1][2];
    if (camera[2] > 0.0) {
        double sx = camera[0] / camera[2], sy = camera[1] / camera[2];
        a -= sx * view->m[2][0];
        b -= sx * view->m[2][2];
        c -= sy * view->m[2][0];
        d -= sy * view->m[2][2];
    }
    double det = a * d - b * c, wx, wz;
    if (fabs(det) > 4096.0) {
        double sign = det < 0.0 ? -1.0 : 1.0;
        wx = sign * (d * x - b * y);
        wz = sign * (a * y - c * x);
    } else {
        /* Edge-on ground has no unique inverse. Up moves into the scene. */
        wx = view->m[0][0] * x - view->m[2][0] * y;
        wz = view->m[0][2] * x - view->m[2][2] * y;
    }
    double largest = fmax(fabs(wx), fabs(wz));
    if (!largest) return 0;
    *yaw = (s16)(ratan2((s32)(4096.0 * wx / largest), (s32)(4096.0 * wz / largest)) & 4095);
    return 1;
}

int peFieldPrepareMovement(Task* task, short* yaw)
{
    /* Anchor the heading at a camera cut, not on every frame. In the
     * original view keep compensating for perspective as the player moves. */
    static struct {
        Task* player;
        int stage, area, room, view, x, y, analog, locked;
        s16 yaw;
    } last;
    if (!fieldAcceptsMovement(task)) {
        /* A view reload can temporarily suspend polling. */
        if (!gGameSession || (!gGameSession->viewDirty && !gPadStates[0].inputBlockPolls))
            last.player = NULL;
        return 0;
    }
    const PadRawPort* raw = &gPadRawPorts[0];
    if (raw->status || (raw->controllerId != PAD_INPUT_FORMAT_ANALOG && raw->controllerId != PAD_INPUT_FORMAT_DIGITAL)) {
        last.player = NULL;
        return 0;
    }

    unsigned physical = (u16)~((unsigned)raw->buttonsHigh << 8 | raw->buttonsLow);
    GameActor* actor = task->work;
    const int walkDefault = gMcSaveData[MEMORY_CARD_SAVE_LIVE].state.moveMode == MEMORY_CARD_OPTION_MOVEMENT_WALK;
    int modifierAllowed = !(peFieldInputSuppression() & PAD_BUTTON_CROSS);
    int modifierButton = gMcSaveData[MEMORY_CARD_SAVE_LIVE].state.buttonLayout == MEMORY_CARD_OPTION_BUTTON_LAYOUT_B
        ? PAD_BUTTON_SQUARE : PAD_BUTTON_CIRCLE;
    int modifier = modifierAllowed && (physical & modifierButton);
    int analog = !(physical & DIRECTIONS);
    int x, y;
    if (physical & DIRECTIONS) {
        /* Keyboard bindings and a physical D-pad have priority over stick drift. */
        x = !!(physical & PAD_BUTTON_RIGHT) - !!(physical & PAD_BUTTON_LEFT);
        y = !!(physical & PAD_BUTTON_DOWN) - !!(physical & PAD_BUTTON_UP);
    } else if (raw->controllerId == PAD_INPUT_FORMAT_ANALOG) {
        int rawX = raw->stickAxes[PAD_STICK_LEFT_X], rawY = raw->stickAxes[PAD_STICK_LEFT_Y];
        x = rawX - 128;
        y = rawY - 128;
        if (x < -FULL_AXIS) x = -FULL_AXIS;
        if (y < -FULL_AXIS) y = -FULL_AXIS;
        if (rawX >= NEUTRAL_MIN && rawX <= NEUTRAL_MAX && rawY >= NEUTRAL_MIN && rawY <= NEUTRAL_MAX) {
            x = y = 0;
        } else if (!modifier && modifierAllowed) {
            int run = (x*x + y*y) * 10000 >= FULL_AXIS * FULL_AXIS * RUN_PERCENT * RUN_PERCENT;
            modifier = walkDefault ? run : !run;
        }
    } else {
        last.player = NULL;
        return 0;
    }

    int moving = x || y;
    if (moving) {
        const int view = gGameSession->location.view;
        const int stage = gGameSession->location.stage;
        const int area = gGameSession->location.area;
        const int room = gGameSession->location.roomState;
        /* Ignore stick jitter and magnitude changes. Compare against the
         * pre-cut vector so a gradual turn also releases the heading. */
        int dot = last.x*x + last.y*y, cross = last.x*y - last.y*x;
        int held = last.player == task && last.stage == stage && last.area == area &&
            last.room == room && last.analog == analog && dot > 0 &&
            cross*3 >= -dot && cross*3 <= dot;
        if (held && (last.locked || last.view != view)) {
            *yaw = last.yaw;
            last.locked = 1;
        } else if (screenYaw(task->extra.tmd->coords, x, y, yaw)) {
            last.player = task;
            last.stage = stage; last.area = area; last.room = room; last.view = view;
            last.x = x; last.y = y; last.analog = analog; last.yaw = *yaw;
            last.locked = 0;
        } else {
            moving = 0;
        }
    }
    if (!moving) last.player = NULL;
    if (moving && peScreenRelativeMovement() == PE_FIELD_RUN && modifierAllowed)
        modifier = walkDefault != !!(physical & modifierButton);
    const u16 mask = DIRECTIONS | PAD_BUTTON_CROSS;
    actor->padHeld = (actor->padHeld & ~mask) | (moving ? PAD_BUTTON_UP : 0) | (modifier ? PAD_BUTTON_CROSS : 0);
    actor->padPressed = (actor->padPressed & ~mask) | (actor->padHeld & ~actor->previousPadHeld & mask);
    actor->padReleased = (actor->padReleased & ~mask) | (actor->previousPadHeld & ~actor->padHeld & mask);
    actor->runButtonHeld = modifier;
    actor->movementSign = moving;
    actor->turnSign = 0;
    return moving;
}

void peFieldApplyFacing(Task* task, short yaw)
{
    /* Action, contact and status handlers can take control after reading input. */
    if (!fieldAcceptsMovement(task)) return;
    GameActor* actor = task->work;
    if (actor->movementSign == 1) {
        actor->rotation.vy = yaw;
        actor->turnSign = 0;
    }
}
