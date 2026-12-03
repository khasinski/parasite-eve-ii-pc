#include "port/wardrobe.h"

static int outfit = PE_WARDROBE_STORY;

int peWardrobeGet(void)
{
    return outfit;
}

void peWardrobeSet(int choice)
{
    if (choice >= PE_WARDROBE_STORY && choice < PE_WARDROBE_COUNT)
        outfit = choice;
}

const char *peWardrobeName(int choice)
{
    static const char *const names[PE_WARDROBE_COUNT] = {
        "Story outfit", "Akropolis", "Dryfield", "Starter outfit", "Training"
    };
    if (choice < PE_WARDROBE_STORY || choice >= PE_WARDROBE_COUNT)
        return names[PE_WARDROBE_STORY];
    return names[choice];
}

int peWardrobeResolve(int characterId, int storyVariant)
{
    /* Character 2 uses a different rig. Special and empty selectors retain
     * their original resource semantics even while an outfit is requested. */
    if (characterId == 1 && storyVariant > 0 && storyVariant < PE_WARDROBE_COUNT &&
        outfit != PE_WARDROBE_STORY)
        return outfit;
    return storyVariant;
}
