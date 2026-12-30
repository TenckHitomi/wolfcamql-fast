#ifndef CL_PIPE_H
#define CL_PIPE_H

#include "../qcommon/q_shared.h"

qboolean CL_PipeOpen(const char *baseName, int width, int height, int fps, const char *pixFmt, int audioRate, int audioChannels, int audioBits);
void CL_PipeWriteVideoFrame(const byte *bgra, int byteCount);
void CL_PipeWriteAudioSamples(const byte *pcm, int byteCount);
void CL_PipeClose(void);
qboolean CL_PipeActive(void);

#endif
