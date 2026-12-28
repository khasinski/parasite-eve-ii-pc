#include <stdio.h>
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
#include "../src/main/pad.h"
#include "port/field_controls.h"

Task* gPlayerActorTasks[PLAYER_ACTOR_TASK_COUNT];
GameSession* gGameSession;
GameDebugState* gGameDebugState;
DisplayState gDisplayState;
GfxCoord gGfxViewRotCoord, gGfxViewOffsetCoord, gGfxViewCoord;
PlayerStatus gPlayerStatus;
McSaveData gMcSaveData[MEMORY_CARD_SAVE_COUNT];
PadState gPadStates[PAD_PORT_COUNT];
PadRawPort gPadRawPorts[PAD_PORT_COUNT];

static int enabled;
static unsigned suppression;
int peScreenRelativeMovement(void) { return enabled; }
unsigned peFieldInputSuppression(void) { return suppression; }

static void physicalButtons(unsigned buttons)
{
    gPadRawPorts[0].buttonsHigh = (u8)(~buttons >> 8);
    gPadRawPorts[0].buttonsLow = (u8)~buttons;
}

#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

int main(void)
{
    GameSession session = {0};
    GameDebugState debug = {0};
    GameActor actor = {0};
    Task task = {0};
    TmdObject model = {0};
    GfxCoord root = {0};
    s16 yaw;
    task.work = &actor; task.extra.tmd = &model; model.coords = &root;
    gPlayerActorTasks[PLAYER_ACTOR_TASK_PLAYER] = &task;
    gGameSession = &session; gGameDebugState = &debug;
    session.location.stage = session.location.area = session.location.roomState = session.location.view = 1;
    gDisplayState.demoScene = DISPLAY_DEMO_NONE; gDisplayState.pendingMode = DISPLAY_MODE_NONE;
    gPlayerStatus.hp = 100;
    gMcSaveData[MEMORY_CARD_SAVE_LIVE].state.moveMode = MEMORY_CARD_OPTION_MOVEMENT_WALK;
    PadRawPort* pad = &gPadRawPorts[0];
    pad->controllerId = PAD_INPUT_FORMAT_DIGITAL;
    /* Camera looks along +Z. Actor initially faces -Z. Up must walk forward immediately. */
    gGfxViewRotCoord.coord.m[0][0] = gGfxViewRotCoord.coord.m[1][1] = gGfxViewRotCoord.coord.m[2][2] = 4096;
    actor.rotation.vy = 2048;
    physicalButtons(PAD_BUTTON_UP);
    CHECK(!peFieldPrepareMovement(&task, &yaw));
    enabled = 1;
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw == 0);
    peFieldApplyFacing(&task, yaw);
    CHECK(actor.rotation.vy == 0 && actor.movementSign == 1 && !actor.turnSign);
    /* Keep travelling in world space across a camera cut until release. */
    session.viewDirty = 1;
    CHECK(!peFieldPrepareMovement(&task, &yaw));
    session.viewDirty = 0;
    session.location.view++;
    gGfxViewRotCoord.coord.m[0][0] = gGfxViewRotCoord.coord.m[2][2] = 0;
    gGfxViewRotCoord.coord.m[0][2] = -4096; gGfxViewRotCoord.coord.m[2][0] = 4096;
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw == 0);
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw == 0);
    physicalButtons(0);
    CHECK(!peFieldPrepareMovement(&task, &yaw));
    physicalButtons(PAD_BUTTON_UP);
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw == 1024);
    physicalButtons(PAD_BUTTON_DOWN | PAD_BUTTON_LEFT | PAD_BUTTON_RIGHT);
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw == 3072);
    pad->controllerId = PAD_INPUT_FORMAT_ANALOG;
    physicalButtons(0);
    pad->stickAxes[PAD_STICK_LEFT_X] = 0x5a; pad->stickAxes[PAD_STICK_LEFT_Y] = 0xa0;
    CHECK(!peFieldPrepareMovement(&task, &yaw) && actor.movementSign == 0);
    pad->stickAxes[PAD_STICK_LEFT_X] = 0xa1;
    CHECK(peFieldPrepareMovement(&task, &yaw) && !actor.runButtonHeld);
    pad->stickAxes[PAD_STICK_LEFT_X] = 255;
    CHECK(peFieldPrepareMovement(&task, &yaw) && actor.runButtonHeld);
    s16 before = yaw;
    session.location.view++;
    pad->stickAxes[PAD_STICK_LEFT_Y] += 2;
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw == before);
    pad->stickAxes[PAD_STICK_LEFT_X] = 128;
    pad->stickAxes[PAD_STICK_LEFT_Y] = 70;
    enabled = PE_FIELD_RUN;
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw == 1024 && actor.runButtonHeld);
    physicalButtons(PAD_BUTTON_CIRCLE);
    CHECK(peFieldPrepareMovement(&task, &yaw) && !actor.runButtonHeld);
    enabled = PE_FIELD_SCREEN;
    /* Only the field movement bits may change. A simultaneous action edge survives. */
    physicalButtons(PAD_BUTTON_UP | PAD_BUTTON_CIRCLE);
    actor.padPressed = PAD_BUTTON_TRIANGLE;
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw == 1024 && actor.runButtonHeld);
    CHECK(actor.padPressed & PAD_BUTTON_TRIANGLE);
    session.uiOpen = 1;
    CHECK(!peFieldPrepareMovement(&task, &yaw));
    session.uiOpen = 0; suppression = PAD_BUTTON_UP;
    CHECK(!peFieldPrepareMovement(&task, &yaw));
    suppression = 0; actor.state = 2; actor.rotation.vy = 567;
    peFieldApplyFacing(&task, 0);
    CHECK(!peFieldPrepareMovement(&task, &yaw) && actor.rotation.vy == 567);
    /* Under perspective, Up near the right edge needs some world +X to
     * project straight up. Moving at the left edge needs the opposite bias. */
    actor.state = 0;
    gGfxViewRotCoord.coord.m[0][0] = 4096;
    gGfxViewRotCoord.coord.m[0][2] = gGfxViewRotCoord.coord.m[2][0] = 0;
    gGfxViewRotCoord.coord.m[1][1] = gGfxViewRotCoord.coord.m[2][1] = gGfxViewRotCoord.coord.m[2][2] = 2896;
    gGfxViewRotCoord.coord.m[1][2] = -2896;
    gGfxViewOffsetCoord.coord.t[2] = 2000;
    root.coord.t[0] = 1000; root.coord.t[2] = 5000;
    physicalButtons(PAD_BUTTON_UP);
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw >= 80 && yaw <= 86);
    root.coord.t[0] = -1000;
    CHECK(peFieldPrepareMovement(&task, &yaw) && yaw >= 4096-86 && yaw <= 4096-80);
    return 0;
}
