#include "nano_lua_port.h"
#include "hb_sdk.h"
#include <stdint.h>
#include <time.h>

time_t time(time_t *timer)
{
    static const uint8_t days_before_month[] = {
        0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
    };
    hb_rtc_time_t rtc;
    hb_rtc_read(&rtc);

    time_t timestamp = 0;
    if (rtc.year >= 1970 && rtc.month >= 1 && rtc.month <= 12 &&
        rtc.day_of_month >= 1 && rtc.day_of_month <= 31 &&
        rtc.hours < 24 && rtc.minutes < 60 && rtc.seconds < 60) {
        int64_t year = rtc.year;
        int64_t days = (year - 1970) * 365 +
                       (year - 1969) / 4 -
                       (year - 1901) / 100 +
                       (year - 1601) / 400;
        days += days_before_month[rtc.month - 1];
        if (rtc.month > 2 && (rtc.year % 4 == 0) &&
            ((rtc.year % 100 != 0) || (rtc.year % 400 == 0)))
            days++;
        days += rtc.day_of_month - 1;
        timestamp = (time_t)(days * 86400 + rtc.hours * 3600 +
                             rtc.minutes * 60 + rtc.seconds);
    }
    if (timer) *timer = timestamp;
    return timestamp;
}

clock_t clock(void)
{
    uint64_t ticks = (uint64_t)hb_time_uptime_ms() * CLOCKS_PER_SEC / 1000;
    return (clock_t)ticks;
}

int *__errno(void)
{
    static int error_number;
    return &error_number;
}

void *memchr(const void *memory, int value, size_t length)
{
    const unsigned char *bytes = (const unsigned char *)memory;
    for (size_t i = 0; i < length; i++) {
        if (bytes[i] == (unsigned char)value)
            return (void *)(bytes + i);
    }
    return NULL;
}

size_t strspn(const char *text, const char *accepted)
{
    size_t length = 0;
    while (text[length]) {
        const char *candidate = accepted;
        while (*candidate && *candidate != text[length]) candidate++;
        if (!*candidate) break;
        length++;
    }
    return length;
}

char *strpbrk(const char *text, const char *accepted)
{
    for (; *text; text++) {
        const char *candidate = accepted;
        while (*candidate && *candidate != *text) candidate++;
        if (*candidate) return (char *)text;
    }
    return NULL;
}

int strcoll(const char *left, const char *right)
{
    const unsigned char *a = (const unsigned char *)left;
    const unsigned char *b = (const unsigned char *)right;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)*a - (int)*b;
}
