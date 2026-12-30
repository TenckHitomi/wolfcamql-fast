#include "tr_pbo.h"
#include "tr_common.h"

#ifdef USE_LOCAL_HEADERS
#include "SDL.h"
#else
#include <SDL.h>
#endif

#define PBO_RING_SIZE 3

#ifndef GL_PIXEL_PACK_BUFFER
#define GL_PIXEL_PACK_BUFFER 0x88EB
#endif
#ifndef GL_STREAM_READ
#define GL_STREAM_READ 0x88E1
#endif
#ifndef GL_READ_ONLY
#define GL_READ_ONLY 0x88B8
#endif

typedef void (APIENTRY *pboGenBuffers_t)(GLsizei n, GLuint *buffers);
typedef void (APIENTRY *pboDeleteBuffers_t)(GLsizei n, const GLuint *buffers);
typedef void (APIENTRY *pboBindBuffer_t)(GLenum target, GLuint buffer);
typedef void (APIENTRY *pboBufferData_t)(GLenum target, ptrdiff_t size, const GLvoid *data, GLenum usage);
typedef void *(APIENTRY *pboMapBuffer_t)(GLenum target, GLenum access);
typedef GLboolean (APIENTRY *pboUnmapBuffer_t)(GLenum target);
typedef void (APIENTRY *pboReadPixels_t)(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLvoid *pixels);

static pboGenBuffers_t pglGenBuffers;
static pboDeleteBuffers_t pglDeleteBuffers;
static pboBindBuffer_t pglBindBuffer;
static pboBufferData_t pglBufferData;
static pboMapBuffer_t pglMapBuffer;
static pboUnmapBuffer_t pglUnmapBuffer;
static pboReadPixels_t pglReadPixels;

static GLuint pboIds[PBO_RING_SIZE];
static qboolean pboReady[PBO_RING_SIZE];
static qboolean pboGamma[PBO_RING_SIZE];
static int pboWidth, pboHeight;
static int pboByteSize;
static int pboWriteIdx;
static byte *pboStaging;
static qboolean pboInitialized;
static qboolean pboProcsLoaded;

void R_GammaCorrect(byte *buffer, int bufSize);

static qboolean PBO_LoadProcs(void)
{
	if (pboProcsLoaded) {
		return pglGenBuffers != NULL;
	}
	pboProcsLoaded = qtrue;
	pglGenBuffers = (pboGenBuffers_t)SDL_GL_GetProcAddress("glGenBuffers");
	pglDeleteBuffers = (pboDeleteBuffers_t)SDL_GL_GetProcAddress("glDeleteBuffers");
	pglBindBuffer = (pboBindBuffer_t)SDL_GL_GetProcAddress("glBindBuffer");
	pglBufferData = (pboBufferData_t)SDL_GL_GetProcAddress("glBufferData");
	pglMapBuffer = (pboMapBuffer_t)SDL_GL_GetProcAddress("glMapBuffer");
	pglUnmapBuffer = (pboUnmapBuffer_t)SDL_GL_GetProcAddress("glUnmapBuffer");
	pglReadPixels = (pboReadPixels_t)SDL_GL_GetProcAddress("glReadPixels");
	return pglGenBuffers && pglDeleteBuffers && pglBindBuffer && pglBufferData && pglMapBuffer && pglUnmapBuffer && pglReadPixels;
}

void R_PBO_Init(int width, int height)
{
	int i;
	int byteSize = width * height * 4;

	if (pboInitialized && pboWidth == width && pboHeight == height) {
		return;
	}
	R_PBO_Shutdown();

	if (!PBO_LoadProcs() || byteSize <= 0) {
		return;
	}

	pboStaging = (byte *)malloc((size_t)byteSize);
	if (!pboStaging) {
		return;
	}

	pglGenBuffers(PBO_RING_SIZE, pboIds);
	for (i = 0; i < PBO_RING_SIZE; i++) {
		pglBindBuffer(GL_PIXEL_PACK_BUFFER, pboIds[i]);
		pglBufferData(GL_PIXEL_PACK_BUFFER, byteSize, NULL, GL_STREAM_READ);
		pboReady[i] = qfalse;
		pboGamma[i] = qfalse;
	}
	pglBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

	pboWidth = width;
	pboHeight = height;
	pboByteSize = byteSize;
	pboWriteIdx = 0;
	pboInitialized = qtrue;
}

void R_PBO_Shutdown(void)
{
	if (pboInitialized) {
		pglBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
		pglDeleteBuffers(PBO_RING_SIZE, pboIds);
		Com_Memset(pboIds, 0, sizeof(pboIds));
		Com_Memset(pboReady, 0, sizeof(pboReady));
		pboInitialized = qfalse;
	}
	if (pboStaging) {
		free(pboStaging);
		pboStaging = NULL;
	}
	pboWidth = 0;
	pboHeight = 0;
	pboByteSize = 0;
	pboWriteIdx = 0;
}

static void PBO_DrainSlot(int slot, pboFrameConsume_t consume)
{
	void *mapped;

	if (!pboReady[slot]) {
		return;
	}
	pboReady[slot] = qfalse;
	pglBindBuffer(GL_PIXEL_PACK_BUFFER, pboIds[slot]);
	mapped = pglMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
	if (mapped) {
		Com_Memcpy(pboStaging, mapped, (size_t)pboByteSize);
		pglUnmapBuffer(GL_PIXEL_PACK_BUFFER);
		if (pboGamma[slot]) {
			R_GammaCorrect(pboStaging, pboByteSize);
		}
		if (consume) {
			consume(pboStaging, pboByteSize);
		}
	}
	pglBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
}

qboolean R_PBO_ReadFrame(int width, int height, qboolean applyGamma, pboFrameConsume_t consume)
{
	int slot;

	R_PBO_Init(width, height);
	if (!pboInitialized) {
		return qfalse;
	}

	slot = pboWriteIdx % PBO_RING_SIZE;
	if (pboReady[slot]) {
		PBO_DrainSlot(slot, consume);
	}

	pglBindBuffer(GL_PIXEL_PACK_BUFFER, pboIds[slot]);
	pglReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, 0);
	pglBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

	pboReady[slot] = qtrue;
	pboGamma[slot] = applyGamma;
	pboWriteIdx++;
	return qtrue;
}

void R_PBO_Flush(pboFrameConsume_t consume)
{
	int i;

	if (!pboInitialized) {
		return;
	}
	for (i = 0; i < PBO_RING_SIZE; i++) {
		int slot = (pboWriteIdx + i) % PBO_RING_SIZE;
		PBO_DrainSlot(slot, consume);
	}
}
