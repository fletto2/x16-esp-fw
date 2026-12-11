// SPDX-License-Identifier: GPL-3.0-only
// Last LOGBUF_SIZE bytes of the log, for GET /log. Hooks esp_log's vprintf
// and keeps passing everything to the previous one.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "defs.h"

#define LOGBUF_SIZE 16384

static char             *s_buf = NULL;
static size_t            s_head = 0;
static bool              s_wrapped = false;
static SemaphoreHandle_t s_lock = NULL;
static vprintf_like_t    s_prev = NULL;
// formatted here, not on the caller's stack; longer lines are cut
static char              s_line[256];

static int logbuf_vprintf(const char *fmt, va_list ap)
{
    va_list ap2;
    int     res, n;

    va_copy(ap2, ap);
    res = s_prev(fmt, ap);

    // never block the logging task for long; a line that misses the lock is
    // left out of the buffer (it still went to the console above)
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        n = vsnprintf(s_line, sizeof(s_line), fmt, ap2);
        if (n > (int)sizeof(s_line) - 1)
            n = sizeof(s_line) - 1;
        for (int i = 0; i < n; i++) {
            s_buf[s_head++] = s_line[i];
            if (s_head == LOGBUF_SIZE) {
                s_head = 0;
                s_wrapped = true;
            }
        }
        xSemaphoreGive(s_lock);
    }
    va_end(ap2);

    return res;
}

// PSRAM if there is any. Without the buffer or the lock the hook is not
// installed and logbuf_copy() returns NULL.
void logbuf_init()
{
    s_buf = heap_caps_malloc(LOGBUF_SIZE, MALLOC_CAP_SPIRAM);
    if (s_buf == NULL)
        s_buf = malloc(LOGBUF_SIZE);
    s_lock = xSemaphoreCreateMutex();
    if (s_buf == NULL || s_lock == NULL)
        return;
    s_prev = esp_log_set_vprintf(logbuf_vprintf);
}

// oldest first; returns a malloc'd copy and its length, or NULL
char *logbuf_copy(size_t *len_out)
{
    char *out;

    *len_out = 0;
    if (s_prev == NULL)
        return NULL;
    out = malloc(LOGBUF_SIZE);
    if (out == NULL)
        return NULL;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_wrapped) {
        memcpy(out, s_buf + s_head, LOGBUF_SIZE - s_head);
        memcpy(out + LOGBUF_SIZE - s_head, s_buf, s_head);
        *len_out = LOGBUF_SIZE;
    } else {
        memcpy(out, s_buf, s_head);
        *len_out = s_head;
    }
    xSemaphoreGive(s_lock);

    return out;
}
