#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "log.h"

#include "xsdk/log.h"

// xSDK writes stdout, stderr and xsdk_log_write* to <title>.log beside the .xex and, when
// dbgprint.txt is present, to DbgPrint. ANSI colour codes would end up in that text file, so the
// console backend uses plain text prefixes instead of the desktop escape sequences.

enum { X360_LOG_BUFFER_BYTES = 2048 };

void platformLog(const logType type, const char *format, va_list va) {
    const char *prefix = "";
    switch (type) {
        case LOG_TYPE_NORMAL:
            break;
        case LOG_TYPE_WARNING:
            prefix = "Warning: ";
            break;
        case LOG_TYPE_ERROR:
            prefix = "Error: ";
            break;
        case LOG_TYPE_DEBUG:
            prefix = "Debug: ";
            break;
        default:
            break;
    }

    char buffer[X360_LOG_BUFFER_BYTES];
    int written = snprintf(buffer, sizeof(buffer), "%s", prefix);
    if (written < 0 || (size_t) written >= sizeof(buffer))
        return;

    // vsnprintf returns the length it would have written. Truncate rather than overrun: the log is
    // diagnostic output and must never take the title down.
    vsnprintf(buffer + written, sizeof(buffer) - (size_t) written, format, va);
    buffer[sizeof(buffer) - 1] = '\0';

    xsdk_log_write_bytes(buffer, strlen(buffer));
}
