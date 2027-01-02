/* Plays the clips that lie beside it through Media Foundation, as a game plays its videos. */
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include "common.h"

static void play(const char *name)
{
    WCHAR path[MAX_PATH], *end;
    IMFSourceReader *reader = NULL;
    IMFMediaType *type = NULL;
    unsigned frames = 0;
    const char *step = "open";
    HRESULT result;

    GetModuleFileNameW(NULL, path, MAX_PATH);
    end = wcsrchr(path, '\\') + 1;
    MultiByteToWideChar(CP_ACP, 0, name, -1, end, MAX_PATH - (int)(end - path));
    result = MFCreateSourceReaderFromURL(path, NULL, &reader);
    if (SUCCEEDED(result))
    {
        step = "decoder";
        MFCreateMediaType(&type);
        IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
        result = IMFSourceReader_SetCurrentMediaType(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, type);
        IMFMediaType_Release(type);
    }
    while (SUCCEEDED(result) && frames < 600)
    {
        IMFSample *sample = NULL;
        DWORD flags = 0;

        step = "decode";
        result = IMFSourceReader_ReadSample(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, &flags, NULL, &sample);
        if (sample) frames++, IMFSample_Release(sample);
        if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) break;
    }
    if (reader) IMFSourceReader_Release(reader);
    if (FAILED(result)) note("video %s failed at %s %08lx after %u", name, step, (unsigned long)result, frames);
    else note("video %s frames %u", name, frames);
}

int main(void)
{
    static const char *clips[] = { "wmv1.wmv", "wmv2.wmv", "wmv9.wmv", "vc1.wmv", "h264.mp4" };
    unsigned i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL))) note("no media foundation");
    for (i = 0; i < sizeof(clips) / sizeof(*clips); i++) play(clips[i]);
    note("video done");
    MFShutdown();
    return 0;
}
