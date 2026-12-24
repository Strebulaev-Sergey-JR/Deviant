/* Shared by the test programs: a log the device test reads, and a controller reader. */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <xinput.h>

static void note(const char *format, ...)
{
    FILE *log = fopen("C:\\gamedeck-test.log", "a");
    va_list args;

    if (!log) return;
    va_start(args, format);
    vfprintf(log, format, args);
    va_end(args);
    fputc('\n', log);
    fclose(log);
}
