#include "port/wardrobe.h"
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    CHECK(peWardrobeGet() == PE_WARDROBE_STORY);
    for (int choice = PE_WARDROBE_STORY; choice < PE_WARDROBE_COUNT; ++choice) {
        peWardrobeSet(choice);
        CHECK(peWardrobeGet() == choice);
        CHECK(*peWardrobeName(choice));
        for (int earlier = 0; earlier < choice; ++earlier)
            CHECK(strcmp(peWardrobeName(earlier), peWardrobeName(choice)) != 0);
        for (int story = 1; story <= 4; ++story) {
            CHECK(peWardrobeResolve(1, story) == (choice == PE_WARDROBE_STORY ? story : choice));
            CHECK(peWardrobeResolve(2, story) == story);
        }
        CHECK(peWardrobeResolve(1, 0) == 0);
        CHECK(peWardrobeResolve(1, 5) == 5);
        CHECK(peWardrobeResolve(0, 1) == 1);
        peWardrobeSet(-1);
        peWardrobeSet(PE_WARDROBE_COUNT);
        CHECK(peWardrobeGet() == choice);
    }
    peWardrobeSet(PE_WARDROBE_STORY);
    CHECK(peWardrobeResolve(1, 2) == 2);
    return 0;
}
