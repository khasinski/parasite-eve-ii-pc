#ifndef PE2_PORT_WARDROBE_H
#define PE2_PORT_WARDROBE_H

/* Host preference. Values 1 through 4 match Aya's native resource selectors. */
enum { PE_WARDROBE_STORY = 0, PE_WARDROBE_COUNT = 5 };
int peWardrobeGet(void);
void peWardrobeSet(int choice);
const char *peWardrobeName(int choice);
int peWardrobeResolve(int characterId, int storyVariant);

#endif
