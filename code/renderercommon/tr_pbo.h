#ifndef TR_PBO_H
#define TR_PBO_H

#include "../qcommon/q_shared.h"

typedef void (*pboFrameConsume_t)(const byte *bgra, int byteCount);

void R_PBO_Init(int width, int height);
void R_PBO_Shutdown(void);
qboolean R_PBO_ReadFrame(int width, int height, qboolean applyGamma, pboFrameConsume_t consume);
void R_PBO_Flush(pboFrameConsume_t consume);

#endif
