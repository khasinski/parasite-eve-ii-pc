#include "main/ui.h"

void uiSetPromptText(const u8* text, s32 unused2, s32 unused3)
{
    if (gUiPromptObject != NULL) {
        // The task payload carries an address; the prompt only reads its text.
        gUiPromptObject->owner->spawnArg1.pointer = (void*)text;
    }
}

void uiSetPromptPeItem(s32 peItemId, s32 unused2, s32 unused3)
{
    if (gUiPromptObject != NULL) {
        // Replace the entire borrowed text pointer. The caption tests all
        // host bits to distinguish an ability id from a string address.
        gUiPromptObject->owner->spawnArg1 = TaskArg_S32(peItemId);
    }
}
