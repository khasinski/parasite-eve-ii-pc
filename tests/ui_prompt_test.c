#include "main/ui.h"
#include <assert.h>

UiObject* gUiPromptObject;

int main(void)
{
    Task owner = {0};
    UiObject prompt = {.owner = &owner};
    const u8 text[] = "Choose an ability";
    gUiPromptObject = &prompt;
    uiSetPromptText(text, 0, 0);
    assert(owner.spawnArg1.pointer == text);
    /* A 32-bit store over that pointer left the high half of the address
     * attached to the ability id in the P.Energy menu on 64-bit Linux. */
    uiSetPromptPeItem(0x301, 0, 0);
    assert(TASK_ARG_WORD(owner.spawnArg1) == 0x301);
    uiSetPromptText(text, 0, 0);
    uiSetPromptPeItem(0, 0, 0);
    assert(TASK_ARG_WORD(owner.spawnArg1) == 0);
    return 0;
}
