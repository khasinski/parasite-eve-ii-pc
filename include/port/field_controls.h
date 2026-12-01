#ifndef PE2_FIELD_CONTROLS_H
#define PE2_FIELD_CONTROLS_H

struct Task;

int peScreenRelativeMovement(void);
unsigned peFieldInputSuppression(void);
int peFieldPrepareMovement(struct Task* player, short* yaw);
void peFieldApplyFacing(struct Task* player, short yaw);

#endif
