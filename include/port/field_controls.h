#ifndef PE2_FIELD_CONTROLS_H
#define PE2_FIELD_CONTROLS_H

struct Task;

enum { PE_FIELD_TANK, PE_FIELD_SCREEN, PE_FIELD_RUN, PE_FIELD_MODES };

int peScreenRelativeMovement(void);
unsigned peFieldInputSuppression(void);
int peFieldPrepareMovement(struct Task* player, short* yaw);
void peFieldApplyFacing(struct Task* player, short yaw);

#endif
