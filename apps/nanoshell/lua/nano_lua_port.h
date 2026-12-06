#ifndef NANO_LUA_PORT_H
#define NANO_LUA_PORT_H

#include <stddef.h>
#include <stdbool.h>
#include <stdlib.h>

void lua_nano_write(const char *text, size_t length);
void lua_nano_newline(void);
void lua_nano_write_error(const char *format, const char *argument);
void *memchr(const void *memory, int value, size_t length);
size_t strspn(const char *text, const char *accepted);
char *strpbrk(const char *text, const char *accepted);
int strcoll(const char *left, const char *right);
int lv_snprintf(char *buffer, size_t count, const char *format, ...);
char *strstr(const char *text, const char *search);
char *strerror(int error);
double strtod(const char *text, char **end);
bool lua_nano_fs_set_cwd(const char *path);
void abort(void);
char *getenv(const char *name);
void *malloc(size_t size);
void free(void *pointer);
void *realloc(void *pointer, size_t size);

#define lua_writestring(text, length) lua_nano_write((text), (length))
#define lua_writeline() lua_nano_newline()
#define lua_writestringerror(format, argument) \
    lua_nano_write_error((format), (argument))

#endif
