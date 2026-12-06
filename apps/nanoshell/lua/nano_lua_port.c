#include "nano_lua_port.h"
#include "hb_sdk.h"
#include "hb_heap.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define NANO_FS_HANDLE_COUNT 8
#define NANO_FS_PATH_CAP 256
#define NANO_FS_ROOT "/Data/NanoShell"

typedef struct {
    char path[NANO_FS_PATH_CAP];
    char *data;
    uint32_t size;
    uint32_t capacity;
    uint32_t position;
    bool readable;
    bool writable;
    bool append;
    bool dirty;
} nano_fs_handle_t;

static nano_fs_handle_t s_fs_handles[NANO_FS_HANDLE_COUNT];
static char s_fs_cwd[NANO_FS_PATH_CAP] = NANO_FS_ROOT;

void __cxa_begin_cleanup(void)
{
}

void __cxa_call_unexpected(void)
{
}

int __cxa_type_match(void)
{
    return 0;
}

static bool nano_fs_path(const char *input, char *path, uint32_t capacity)
{
    static const char root[] = NANO_FS_ROOT;
    uint32_t used = 0;
    const char *part = input;

    if (!input || !input[0] || !capacity) return false;
    if (input[0] == '/') {
        uint32_t root_length = (uint32_t)sizeof root - 1;
        if (strncmp(input, root, root_length) != 0 ||
            (input[root_length] && input[root_length] != '/'))
            return false;
        part = input + root_length;
        used = root_length;
        if (used + 1 >= capacity) return false;
        memcpy(path, root, used);
        path[used] = 0;
    } else {
        used = (uint32_t)strlen(s_fs_cwd);
        if (used + 1 >= capacity) return false;
        memcpy(path, s_fs_cwd, used);
        if (used == 0 || path[used - 1] != '/') path[used++] = '/';
        path[used] = 0;
    }

    while (*part) {
        while (*part == '/') part++;
        if (!*part) break;
        const char *start = part;
        while (*part && *part != '/') {
            if (*part == '\\' || (unsigned char)*part < 0x20)
                return false;
            part++;
        }
        uint32_t length = (uint32_t)(part - start);
        if (length == 1 && start[0] == '.') continue;
        if (length == 2 && start[0] == '.' && start[1] == '.') return false;
        if (!length || used + length + 1 >= capacity) return false;
        if (used && path[used - 1] != '/') path[used++] = '/';
        memcpy(path + used, start, length);
        used += length;
        path[used] = 0;
    }
    return true;
}

bool lua_nano_fs_set_cwd(const char *path)
{
    char resolved[NANO_FS_PATH_CAP];
    if (!nano_fs_path(path, resolved, sizeof resolved) ||
        !hb_fs_is_dir(resolved))
        return false;
    memcpy(s_fs_cwd, resolved, strlen(resolved) + 1);
    return true;
}

static nano_fs_handle_t *nano_fs_handle(int fd)
{
    if (fd < 3 || fd >= 3 + NANO_FS_HANDLE_COUNT) return NULL;
    nano_fs_handle_t *handle = &s_fs_handles[fd - 3];
    return handle->data ? handle : NULL;
}

static bool nano_fs_reserve(nano_fs_handle_t *handle, uint32_t required)
{
    if (required <= handle->capacity) return true;
    uint32_t capacity = handle->capacity ? handle->capacity : 64;
    while (capacity < required) {
        if (capacity > 0x7fffffffu) {
            capacity = required;
            break;
        }
        capacity *= 2;
    }
    char *data = hb_os_alloc(capacity);
    if (!data) return false;
    if (handle->size) memcpy(data, handle->data, handle->size);
    if (handle->data) hb_os_free(handle->data);
    handle->data = data;
    handle->capacity = capacity;
    return true;
}

static bool nano_fs_flush(nano_fs_handle_t *handle)
{
    if (!handle->writable || !handle->dirty) return true;
    if (!hb_fs_write(handle->path, handle->data, handle->size)) return false;
    handle->dirty = false;
    return true;
}

static void nano_fs_release(nano_fs_handle_t *handle)
{
    if (handle->data) hb_os_free(handle->data);
    memset(handle, 0, sizeof *handle);
}

int _open(const char *filename, int flags, ...)
{
    char path[NANO_FS_PATH_CAP];
    if (!nano_fs_path(filename, path, sizeof path)) {
        errno = EACCES;
        return -1;
    }

    bool exists = hb_fs_exists(path);
    bool writable = (flags & O_WRONLY) || (flags & O_RDWR);
    bool append = (flags & O_APPEND) != 0;
    if (exists && (flags & O_CREAT) && (flags & O_EXCL)) {
        errno = EEXIST;
        return -1;
    }
    if (!exists && !(flags & O_CREAT)) {
        errno = ENOENT;
        return -1;
    }
    if (exists && hb_fs_is_dir(path)) {
        errno = EISDIR;
        return -1;
    }

    int slot = -1;
    for (int i = 0; i < NANO_FS_HANDLE_COUNT; i++) {
        if (!s_fs_handles[i].data) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        errno = EMFILE;
        return -1;
    }

    nano_fs_handle_t *handle = &s_fs_handles[slot];
    memset(handle, 0, sizeof *handle);
    memcpy(handle->path, path, strlen(path) + 1);
    handle->writable = writable;
    handle->readable = (flags & O_ACCMODE) != O_WRONLY;
    handle->append = append;
    bool truncate = (flags & O_TRUNC) && writable;
    uint32_t size = exists && !truncate ? hb_fs_size(path) : 0;
    if (size == 0xffffffffu || !nano_fs_reserve(handle, size + 1)) {
        nano_fs_release(handle);
        errno = ENOMEM;
        return -1;
    }
    if (size && hb_fs_read_chunked(path, handle->data, size) != size) {
        nano_fs_release(handle);
        errno = EIO;
        return -1;
    }
    if ((!exists || truncate) && !hb_fs_write(path, "", 0)) {
        nano_fs_release(handle);
        errno = EIO;
        return -1;
    }
    handle->size = size;
    handle->position = append ? size : 0;
    return slot + 3;
}

int _close(int fd)
{
    nano_fs_handle_t *handle = nano_fs_handle(fd);
    if (!handle) {
        if (fd >= 0 && fd < 3) return 0;
        errno = EBADF;
        return -1;
    }
    bool ok = nano_fs_flush(handle);
    nano_fs_release(handle);
    if (!ok) {
        errno = EIO;
        return -1;
    }
    return 0;
}

int _getpid(void)
{
    errno = ENOSYS;
    return -1;
}

int _kill(int pid, int signal)
{
    (void)pid;
    (void)signal;
    errno = ENOSYS;
    return -1;
}

int _link(const char *old_path, const char *new_path)
{
    (void)old_path;
    (void)new_path;
    errno = ENOSYS;
    return -1;
}

int _read(int fd, char *buffer, int count)
{
    nano_fs_handle_t *handle = nano_fs_handle(fd);
    if (!handle || !handle->readable || !buffer || count < 0) {
        errno = EBADF;
        return -1;
    }
    uint32_t remaining = handle->position < handle->size
        ? handle->size - handle->position : 0;
    uint32_t amount = (uint32_t)count < remaining
        ? (uint32_t)count : remaining;
    if (amount) {
        memcpy(buffer, handle->data + handle->position, amount);
        handle->position += amount;
    }
    return (int)amount;
}

int _write(int fd, const char *buffer, int count)
{
    if ((fd == 1 || fd == 2) && buffer && count >= 0) {
        lua_nano_write(buffer, (size_t)count);
        return count;
    }
    nano_fs_handle_t *handle = nano_fs_handle(fd);
    if (!handle || !handle->writable || !buffer || count < 0) {
        errno = EBADF;
        return -1;
    }
    if (handle->append) handle->position = handle->size;
    if ((uint32_t)count > 0xffffffffu - handle->position ||
        !nano_fs_reserve(handle, handle->position + (uint32_t)count)) {
        errno = ENOMEM;
        return -1;
    }
    if (handle->position > handle->size)
        memset(handle->data + handle->size, 0,
               handle->position - handle->size);
    memcpy(handle->data + handle->position, buffer, (uint32_t)count);
    handle->position += (uint32_t)count;
    if (handle->position > handle->size) handle->size = handle->position;
    handle->dirty = true;
    return count;
}

int _lseek(int fd, int offset, int whence)
{
    nano_fs_handle_t *handle = nano_fs_handle(fd);
    if (!handle) {
        errno = EBADF;
        return -1;
    }
    int64_t position;
    if (whence == SEEK_SET) position = offset;
    else if (whence == SEEK_CUR) position = (int64_t)handle->position + offset;
    else if (whence == SEEK_END) position = (int64_t)handle->size + offset;
    else {
        errno = EINVAL;
        return -1;
    }
    if (position < 0 || position > 0x7fffffff) {
        errno = EINVAL;
        return -1;
    }
    handle->position = (uint32_t)position;
    return (int)position;
}

int _fstat(int fd, struct stat *status)
{
    if (!status) {
        errno = EFAULT;
        return -1;
    }
    memset(status, 0, sizeof *status);
    if (fd >= 0 && fd < 3) {
        status->st_mode = S_IFCHR;
        return 0;
    }
    nano_fs_handle_t *handle = nano_fs_handle(fd);
    if (!handle) {
        errno = EBADF;
        return -1;
    }
    status->st_mode = S_IFREG | 0666;
    status->st_size = handle->size;
    return 0;
}

int _isatty(int fd)
{
    return fd >= 0 && fd < 3;
}

int _unlink(const char *filename)
{
    char path[NANO_FS_PATH_CAP];
    if (!nano_fs_path(filename, path, sizeof path)) {
        errno = EACCES;
        return -1;
    }
    if (!hb_fs_exists(path)) {
        errno = ENOENT;
        return -1;
    }
    if (!hb_fs_remove(path)) {
        errno = EIO;
        return -1;
    }
    return 0;
}

int _rename(const char *old_name, const char *new_name)
{
    char old_path[NANO_FS_PATH_CAP];
    char new_path[NANO_FS_PATH_CAP];
    if (!nano_fs_path(old_name, old_path, sizeof old_path) ||
        !nano_fs_path(new_name, new_path, sizeof new_path)) {
        errno = EACCES;
        return -1;
    }
    if (strcmp(old_path, new_path) == 0) return 0;
    if (!hb_fs_exists(old_path) || hb_fs_is_dir(old_path)) {
        errno = ENOENT;
        return -1;
    }
    uint32_t size = hb_fs_size(old_path);
    if (size == 0xffffffffu) {
        errno = EIO;
        return -1;
    }
    char *data = hb_os_alloc(size ? size : 1);
    if (!data) {
        errno = ENOMEM;
        return -1;
    }
    bool ok = (!size || hb_fs_read_chunked(old_path, data, size) == size) &&
              hb_fs_write(new_path, data, size);
    hb_os_free(data);
    if (!ok || !hb_fs_remove(old_path)) {
        errno = EIO;
        return -1;
    }
    return 0;
}

void _fini(void)
{
}

typedef struct {
    uint32_t function_offset;
    uint32_t unwind_data;
} nano_exidx_entry_t;

extern const nano_exidx_entry_t __exidx_start[];
extern const nano_exidx_entry_t __exidx_end[];

const nano_exidx_entry_t *__gnu_Unwind_Find_exidx(uintptr_t pc, int *count)
{
    (void)pc;
    if (count) *count = (int)(__exidx_end - __exidx_start);
    return __exidx_start;
}

time_t time(time_t *timer)
{
    static const uint16_t days_before_month[] = {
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
