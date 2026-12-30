#include "cl_pipe.h"
#include "client.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

typedef struct {
	qboolean active;
	char videoTmp[MAX_OSPATH];
	char wavTmp[MAX_OSPATH];
	char logPath[MAX_OSPATH];
	char finalMp4[MAX_OSPATH];
	char ffmpegExe[MAX_OSPATH];
	FILE *wavFile;
	uint32_t wavDataBytes;
	int audioRate;
	int audioChannels;
	int audioBits;
#ifdef _WIN32
	HANDLE pipeWrite;
	HANDLE procHandle;
#else
	FILE *pipeFile;
#endif
} clPipeState_t;

static clPipeState_t pipeState;

static void Pipe_WriteWavHeader(FILE *f, int rate, int channels, int bits, uint32_t dataBytes)
{
	uint8_t hdr[44];
	uint32_t riffSize = 36 + dataBytes;
	uint32_t byteRate = (uint32_t)(rate * channels * (bits / 8));
	uint16_t blockAlign = (uint16_t)(channels * (bits / 8));

	memcpy(hdr + 0, "RIFF", 4);
	memcpy(hdr + 4, &riffSize, 4);
	memcpy(hdr + 8, "WAVEfmt ", 8);
	hdr[16] = 16; hdr[17] = 0; hdr[18] = 0; hdr[19] = 0;
	hdr[20] = 1;  hdr[21] = 0;
	hdr[22] = (uint8_t)channels; hdr[23] = 0;
	memcpy(hdr + 24, &rate, 4);
	memcpy(hdr + 28, &byteRate, 4);
	memcpy(hdr + 32, &blockAlign, 2);
	hdr[34] = (uint8_t)bits; hdr[35] = 0;
	memcpy(hdr + 36, "data", 4);
	memcpy(hdr + 40, &dataBytes, 4);
	fwrite(hdr, 1, sizeof(hdr), f);
}

static void Pipe_BuildEncoderArgs(char *out, size_t outSize, const char *encoder, int qp, int bitrateKbps)
{
	if (bitrateKbps > 0) {
		int maxKbps = (bitrateKbps * 3) / 2;
		int bufKbps = bitrateKbps * 2;
		if (!Q_stricmp(encoder, "h264_nvenc")) {
			Com_sprintf(out, outSize, "-c:v h264_nvenc -preset p5 -tune hq -rc vbr -b:v %dk -maxrate %dk -bufsize %dk -pix_fmt yuv420p", bitrateKbps, maxKbps, bufKbps);
		} else if (!Q_stricmp(encoder, "h264_qsv")) {
			Com_sprintf(out, outSize, "-c:v h264_qsv -preset slower -b:v %dk -maxrate %dk -pix_fmt nv12", bitrateKbps, maxKbps);
		} else if (!Q_stricmp(encoder, "libx264")) {
			Com_sprintf(out, outSize, "-c:v libx264 -preset medium -b:v %dk -maxrate %dk -bufsize %dk -pix_fmt yuv420p", bitrateKbps, maxKbps, bufKbps);
		} else {
			Com_sprintf(out, outSize, "-c:v h264_amf -usage transcoding -quality quality -rc vbr_peak -b:v %dk -maxrate %dk -bufsize %dk -pix_fmt yuv420p", bitrateKbps, maxKbps, bufKbps);
		}
		return;
	}
	if (!Q_stricmp(encoder, "h264_nvenc")) {
		Com_sprintf(out, outSize, "-c:v h264_nvenc -preset p5 -tune hq -rc constqp -qp %d -pix_fmt yuv420p", qp);
	} else if (!Q_stricmp(encoder, "h264_qsv")) {
		Com_sprintf(out, outSize, "-c:v h264_qsv -preset slower -global_quality %d -pix_fmt nv12", qp);
	} else if (!Q_stricmp(encoder, "libx264")) {
		Com_sprintf(out, outSize, "-c:v libx264 -preset veryfast -crf %d -pix_fmt yuv420p", qp);
	} else {
		Com_sprintf(out, outSize,
			"-c:v h264_amf -usage transcoding -quality quality -rc cqp -qp_i %d -qp_p %d -qp_b %d -pix_fmt yuv420p",
			qp, qp + 2, qp + 4);
	}
}

qboolean CL_PipeOpen(const char *baseName, int width, int height, int fps, const char *pixFmt, int audioRate, int audioChannels, int audioBits)
{
	const char *homePath;
	const char *gameDir;
	const char *ffmpeg;
	const char *encoder;
	const char *scaleStr;
	int qp;
	int bitrateKbps;
	int scaleW = 0, scaleH = 0;
	char videoDir[MAX_OSPATH];
	char encArgs[256];
	char vfArgs[128];
	char cmdLine[2048];

	if (pipeState.active) {
		CL_PipeClose();
	}
	Com_Memset(&pipeState, 0, sizeof(pipeState));

	homePath = Cvar_VariableString("fs_homedatapath");
	if (!*homePath) {
		homePath = Cvar_VariableString("fs_homepath");
	}
	gameDir = Cvar_VariableString("fs_game");
	if (!*gameDir) {
		gameDir = BASEGAME;
	}

	Com_sprintf(videoDir, sizeof(videoDir), "%s%c%s%cvideos", homePath, PATH_SEP, gameDir, PATH_SEP);
	Sys_Mkdir(videoDir);

	Com_sprintf(pipeState.videoTmp, sizeof(pipeState.videoTmp), "%s%c%s.video.mp4", videoDir, PATH_SEP, baseName);
	Com_sprintf(pipeState.wavTmp, sizeof(pipeState.wavTmp), "%s%c%s.audio.wav", videoDir, PATH_SEP, baseName);
	Com_sprintf(pipeState.logPath, sizeof(pipeState.logPath), "%s%c%s.ffmpeg.log", videoDir, PATH_SEP, baseName);
	Com_sprintf(pipeState.finalMp4, sizeof(pipeState.finalMp4), "%s%c%s.mp4", videoDir, PATH_SEP, baseName);

	ffmpeg = Cvar_VariableString("cl_ffmpegPath");
	Q_strncpyz(pipeState.ffmpegExe, (*ffmpeg ? ffmpeg : "ffmpeg"), sizeof(pipeState.ffmpegExe));

	encoder = Cvar_VariableString("cl_pipeEncoder");
	if (!*encoder || !Q_stricmp(encoder, "auto")) {
		encoder = "h264_amf";
	}
	qp = Cvar_VariableIntegerValue("cl_pipeQp");
	if (qp <= 0) {
		qp = 18;
	}
	bitrateKbps = Cvar_VariableIntegerValue("cl_pipeBitrateKbps");
	scaleStr = Cvar_VariableString("cl_pipeScale");
	if (scaleStr && *scaleStr && sscanf(scaleStr, "%dx%d", &scaleW, &scaleH) == 2 && scaleW > 0 && scaleH > 0) {
		Com_sprintf(vfArgs, sizeof(vfArgs), "vflip,scale=%d:%d:flags=lanczos", scaleW, scaleH);
	} else {
		Q_strncpyz(vfArgs, "vflip", sizeof(vfArgs));
	}

	pipeState.wavFile = fopen(pipeState.wavTmp, "wb");
	if (!pipeState.wavFile) {
		Com_Printf("^1CL_PipeOpen: failed to open '%s'\n", pipeState.wavTmp);
		return qfalse;
	}
	pipeState.audioRate = audioRate;
	pipeState.audioChannels = audioChannels;
	pipeState.audioBits = audioBits;
	Pipe_WriteWavHeader(pipeState.wavFile, audioRate, audioChannels, audioBits, 0);

	Pipe_BuildEncoderArgs(encArgs, sizeof(encArgs), encoder, qp, bitrateKbps);
	Com_sprintf(cmdLine, sizeof(cmdLine),
		"\"%s\" -hide_banner -loglevel error -y -f rawvideo -pix_fmt %s -s %dx%d -r %d -i pipe:0 -vf %s %s -an \"%s\"",
		pipeState.ffmpegExe, (pixFmt && *pixFmt ? pixFmt : "bgr0"), width, height, fps, vfArgs, encArgs, pipeState.videoTmp);

#ifdef _WIN32
	{
		SECURITY_ATTRIBUTES sa;
		HANDLE pipeRead = NULL;
		HANDLE logHandle = INVALID_HANDLE_VALUE;
		STARTUPINFOA si;
		PROCESS_INFORMATION pi;

		sa.nLength = sizeof(sa);
		sa.lpSecurityDescriptor = NULL;
		sa.bInheritHandle = TRUE;

		if (!CreatePipe(&pipeRead, &pipeState.pipeWrite, &sa, 16 * 1024 * 1024)) {
			Com_Printf("^1CL_PipeOpen: CreatePipe failed\n");
			fclose(pipeState.wavFile);
			pipeState.wavFile = NULL;
			return qfalse;
		}
		SetHandleInformation(pipeState.pipeWrite, HANDLE_FLAG_INHERIT, 0);

		logHandle = CreateFileA(pipeState.logPath, GENERIC_WRITE, FILE_SHARE_READ, &sa,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

		ZeroMemory(&si, sizeof(si));
		si.cb = sizeof(si);
		si.dwFlags = STARTF_USESTDHANDLES;
		si.hStdInput = pipeRead;
		si.hStdOutput = (logHandle != INVALID_HANDLE_VALUE) ? logHandle : GetStdHandle(STD_OUTPUT_HANDLE);
		si.hStdError = (logHandle != INVALID_HANDLE_VALUE) ? logHandle : GetStdHandle(STD_ERROR_HANDLE);

		ZeroMemory(&pi, sizeof(pi));
		if (!CreateProcessA(NULL, cmdLine, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
			Com_Printf("^1CL_PipeOpen: CreateProcessA failed (%lu) for %s\n", GetLastError(), pipeState.ffmpegExe);
			CloseHandle(pipeRead);
			CloseHandle(pipeState.pipeWrite);
			pipeState.pipeWrite = NULL;
			if (logHandle != INVALID_HANDLE_VALUE) CloseHandle(logHandle);
			fclose(pipeState.wavFile);
			pipeState.wavFile = NULL;
			return qfalse;
		}

		CloseHandle(pipeRead);
		CloseHandle(pi.hThread);
		if (logHandle != INVALID_HANDLE_VALUE) CloseHandle(logHandle);
		pipeState.procHandle = pi.hProcess;
	}
#else
	pipeState.pipeFile = popen(cmdLine, "w");
	if (!pipeState.pipeFile) {
		fclose(pipeState.wavFile);
		pipeState.wavFile = NULL;
		return qfalse;
	}
#endif

	pipeState.active = qtrue;
	return qtrue;
}

void CL_PipeWriteVideoFrame(const byte *bgra, int byteCount)
{
	if (!pipeState.active || !bgra || byteCount <= 0) {
		return;
	}
#ifdef _WIN32
	{
		int remaining = byteCount;
		const byte *p = bgra;
		while (remaining > 0) {
			DWORD written = 0;
			if (!WriteFile(pipeState.pipeWrite, p, (DWORD)remaining, &written, NULL) || written == 0) {
				Com_Printf("^1CL_PipeWriteVideoFrame: pipe write failed\n");
				break;
			}
			p += written;
			remaining -= (int)written;
		}
	}
#else
	fwrite(bgra, 1, (size_t)byteCount, pipeState.pipeFile);
#endif
}

void CL_PipeWriteAudioSamples(const byte *pcm, int byteCount)
{
	if (!pipeState.active || !pipeState.wavFile || !pcm || byteCount <= 0) {
		return;
	}
	fwrite(pcm, 1, (size_t)byteCount, pipeState.wavFile);
	pipeState.wavDataBytes += (uint32_t)byteCount;
}

void CL_PipeClose(void)
{
	char muxCmd[2048];
	qboolean encodeOk = qfalse;
	qboolean muxOk = qfalse;
	unsigned long encodeExit = 0;
	unsigned long muxExit = 0;

	if (!pipeState.active) {
		return;
	}
	pipeState.active = qfalse;

	if (pipeState.wavFile) {
		fseek(pipeState.wavFile, 0, SEEK_SET);
		Pipe_WriteWavHeader(pipeState.wavFile, pipeState.audioRate, pipeState.audioChannels, pipeState.audioBits, pipeState.wavDataBytes);
		fclose(pipeState.wavFile);
		pipeState.wavFile = NULL;
	}

#ifdef _WIN32
	if (pipeState.pipeWrite) {
		CloseHandle(pipeState.pipeWrite);
		pipeState.pipeWrite = NULL;
	}
	if (pipeState.procHandle) {
		DWORD exitCode = 1;
		WaitForSingleObject(pipeState.procHandle, INFINITE);
		if (GetExitCodeProcess(pipeState.procHandle, &exitCode)) {
			encodeExit = (unsigned long)exitCode;
			encodeOk = (exitCode == 0);
		}
		CloseHandle(pipeState.procHandle);
		pipeState.procHandle = NULL;
	}
#else
	if (pipeState.pipeFile) {
		int rc = pclose(pipeState.pipeFile);
		encodeExit = (unsigned long)rc;
		encodeOk = (rc == 0);
		pipeState.pipeFile = NULL;
	}
#endif

	if (encodeOk) {
		Com_sprintf(muxCmd, sizeof(muxCmd),
			"\"%s\" -hide_banner -loglevel error -y -i \"%s\" -i \"%s\" -c:v copy -c:a aac -b:a 256k -movflags +faststart \"%s\"",
			pipeState.ffmpegExe, pipeState.videoTmp, pipeState.wavTmp, pipeState.finalMp4);
#ifdef _WIN32
		{
			SECURITY_ATTRIBUTES sa;
			HANDLE logHandle;
			STARTUPINFOA si;
			PROCESS_INFORMATION pi;

			sa.nLength = sizeof(sa);
			sa.lpSecurityDescriptor = NULL;
			sa.bInheritHandle = TRUE;
			logHandle = CreateFileA(pipeState.logPath, FILE_APPEND_DATA, FILE_SHARE_READ, &sa,
				OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

			ZeroMemory(&si, sizeof(si));
			si.cb = sizeof(si);
			if (logHandle != INVALID_HANDLE_VALUE) {
				si.dwFlags = STARTF_USESTDHANDLES;
				si.hStdOutput = logHandle;
				si.hStdError = logHandle;
			}
			ZeroMemory(&pi, sizeof(pi));
			if (CreateProcessA(NULL, muxCmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
				DWORD exitCode = 1;
				WaitForSingleObject(pi.hProcess, INFINITE);
				if (GetExitCodeProcess(pi.hProcess, &exitCode)) {
					muxExit = (unsigned long)exitCode;
					muxOk = (exitCode == 0);
				}
				CloseHandle(pi.hProcess);
				CloseHandle(pi.hThread);
			}
			if (logHandle != INVALID_HANDLE_VALUE) {
				CloseHandle(logHandle);
			}
		}
#else
		{
			int rc = system(muxCmd);
			muxExit = (unsigned long)rc;
			muxOk = (rc == 0);
		}
#endif
	}

	if (muxOk) {
		remove(pipeState.videoTmp);
		remove(pipeState.wavTmp);
		remove(pipeState.logPath);
	} else {
		Com_Printf("^1CL_PipeClose: failed (encode=%lu mux=%lu, see %s)\n", encodeExit, muxExit, pipeState.logPath);
	}
}

qboolean CL_PipeActive(void)
{
	return pipeState.active;
}
