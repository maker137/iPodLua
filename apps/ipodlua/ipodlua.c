#include "hb_sdk.h"
#include "hb_heap.h"
#include "lvgl/lvgl.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include <stdio.h>

#define SHELL_ROOT       "/Data/iPodLua"
#define PATH_CAP         256
#define PART_CAP         64
#define MAX_PARTS        24
#define LINE_CAP         256
#define TOKEN_CAP        128
#define MAX_TOKENS       24
#define OUTPUT_CAP       4096
#define FILE_CAP         8192
#define HISTORY_CAP      12
#define DIR_ENTRY_CAP    64
#define MAX_VARIABLES    12
#define VARIABLE_NAME_CAP 16
#define VARIABLE_VALUE_CAP 128
#define LUA_TEMP_FILE_CAP 8
#define MAX_SCRIPT_DEPTH 3
#define MAX_SCRIPT_ARGS  8
#define MAX_SCRIPT_IF_DEPTH 4
#define EDITOR_MAX       (FILE_CAP - 1)
#define NANO_LUA_MEMORY_CAP (256u * 1024u)

typedef union {
    uint64_t alignment;
    uint32_t size;
} lua_allocation_header_t;

static uint32_t s_lua_memory_used;

static int lua_nano_io_read(lua_State *state);
static int lua_nano_io_read_file(lua_State *state, int file_index,
                                 int first_format, int last_format);
static int lua_nano_io_tmpfile(lua_State *state);
static int lua_nano_os_unavailable(lua_State *state);
static int lua_nano_os_exit(lua_State *state);
static void lua_cleanup_temp_files(void);
int lua_nano_os_tmpname(lua_State *state);

typedef enum {
    TOKEN_WORD,
    TOKEN_SEMICOLON,
    TOKEN_REDIRECT,
    TOKEN_APPEND,
    TOKEN_UNSUPPORTED
} token_kind_t;

typedef struct {
    token_kind_t kind;
    char text[TOKEN_CAP];
} token_t;

typedef struct {
    bool used;
    char name[VARIABLE_NAME_CAP];
    char value[VARIABLE_VALUE_CAP];
} variable_t;

typedef struct {
    char source[FILE_CAP];
    char name[PATH_CAP];
    int argc;
    char argv[MAX_SCRIPT_ARGS][TOKEN_CAP];
    int if_depth;
    bool active;
    bool if_parent_active[MAX_SCRIPT_IF_DEPTH];
    bool if_condition[MAX_SCRIPT_IF_DEPTH];
    bool if_else_seen[MAX_SCRIPT_IF_DEPTH];
} script_frame_t;

static token_t s_parse_tokens[MAX_SCRIPT_DEPTH + 1][MAX_TOKENS];
static token_t s_test_tokens[MAX_TOKENS];
static variable_t s_variables[MAX_VARIABLES];
static script_frame_t s_script_frames[MAX_SCRIPT_DEPTH];
static char s_output[OUTPUT_CAP];
static char s_file[FILE_CAP];
static char s_clean[FILE_CAP];
static char s_cwd[PATH_CAP] = "/";
static char s_history[HISTORY_CAP][LINE_CAP];
static char s_parts[MAX_PARTS][PART_CAP];
static char s_input_copy[LINE_CAP];
static char s_prompt_text[PATH_CAP + 3];
static int s_history_count;
static int s_history_pos;
static int s_script_depth;
static int s_last_status;

static lv_obj_t *s_output_box;
static lv_obj_t *s_output_label;
static lv_obj_t *s_prompt;
static lv_obj_t *s_input;
static lv_obj_t *s_main_screen;
static lv_obj_t *s_editor_screen;
static lv_obj_t *s_editor_textarea;
static lv_obj_t *s_editor_command;
static lv_obj_t *s_editor_status;
static lv_obj_t *s_editor_keyboard;
static lv_obj_t *s_editor_title;
static char s_editor_path[PATH_CAP];
static char s_editor_name[PART_CAP];
static bool s_editor_dirty;
static bool s_editor_insert_mode;
static char s_picker_path[PATH_CAP] = SHELL_ROOT;
static char s_lua_entries[DIR_ENTRY_CAP][PATH_CAP];
static lv_obj_t *s_picker_screen;
static lv_obj_t *s_picker_path_label;
static lv_obj_t *s_picker_list;
static lv_obj_t *s_result_screen;
static lv_obj_t *s_result_title;
static lv_obj_t *s_lua_input;
static lv_obj_t *s_lua_keyboard;
static lua_State *s_running_lua_state;
static lua_State *s_running_lua_thread;
static bool s_lua_waiting_input;
static bool s_lua_input_keep_newline;
static bool s_lua_test_mode;
static uint32_t s_lua_tmp_counter;
static char s_lua_temporary_files[LUA_TEMP_FILE_CAP][PATH_CAP];
static FILE *s_lua_popen_streams[LUA_TEMP_FILE_CAP];
static int s_lua_temporary_file_count;
static int s_lua_entry_count;

static char *load_lua_source(const char *path, uint32_t *source_size);

static uint32_t text_length(const char *text)
{
    uint32_t length = 0;
    while (text[length]) length++;
    return length;
}

static void text_copy(char *dest, const char *src, uint32_t capacity)
{
    uint32_t i = 0;
    if (!capacity) return;
    while (src[i] && i + 1 < capacity) {
        dest[i] = src[i];
        i++;
    }
    dest[i] = 0;
}

static bool text_equal(const char *left, const char *right)
{
    uint32_t i = 0;
    while (left[i] && right[i] && left[i] == right[i]) i++;
    return left[i] == 0 && right[i] == 0;
}

static bool text_starts_with(const char *text, const char *prefix)
{
    uint32_t i = 0;
    while (prefix[i]) {
        if (text[i] != prefix[i]) return false;
        i++;
    }
    return true;
}

static bool text_contains(const char *text, const char *part)
{
    uint32_t length = text_length(text);
    uint32_t part_length = text_length(part);
    if (part_length > length) return false;
    for (uint32_t i = 0; i + part_length <= length; i++) {
        uint32_t j = 0;
        while (j < part_length && text[i + j] == part[j]) j++;
        if (j == part_length) return true;
    }
    return false;
}

static bool append_bytes(char *dest, uint32_t *used, uint32_t capacity,
                         const char *src, uint32_t length)
{
    if (*used + length >= capacity) return false;
    for (uint32_t i = 0; i < length; i++) dest[(*used)++] = src[i];
    dest[*used] = 0;
    return true;
}

static void output_append(const char *text, uint32_t length)
{
    uint32_t used = text_length(s_output);
    if (length >= OUTPUT_CAP) {
        text += length - (OUTPUT_CAP - 1);
        length = OUTPUT_CAP - 1;
        used = 0;
        s_output[0] = 0;
    }
    if (used + length >= OUTPUT_CAP) {
        uint32_t drop = used + length - (OUTPUT_CAP - 1);
        uint32_t boundary = drop;
        while (boundary < used && s_output[boundary] != '\n') boundary++;
        if (boundary < used) drop = boundary + 1;
        else drop = used;
        for (uint32_t i = drop; i <= used; i++)
            s_output[i - drop] = s_output[i];
        used -= drop;
    }
    for (uint32_t i = 0; i < length; i++) s_output[used + i] = text[i];
    s_output[used + length] = 0;
}

static void output_text(const char *text)
{
    output_append(text, text_length(text));
}

static void output_line(const char *text)
{
    output_text(text);
    output_append("\n", 1);
}

void lua_nano_write(const char *text, size_t length)
{
    if (text && length <= 0xffffffffu)
        output_append(text, (uint32_t)length);
}

void lua_nano_newline(void)
{
    output_append("\n", 1);
}

void lua_nano_write_error(const char *format, const char *argument)
{
    if (!format) return;
    for (uint32_t i = 0; format[i]; i++) {
        if (format[i] == '%' && format[i + 1] == 's') {
            if (argument) output_text(argument);
            i++;
        } else {
            output_append(&format[i], 1);
        }
    }
}

static void *lua_heap_allocator(void *userdata, void *pointer,
                               size_t old_size, size_t new_size)
{
    (void)userdata;
    (void)old_size;
    lua_allocation_header_t *old_header = pointer
        ? ((lua_allocation_header_t *)pointer) - 1 : NULL;
    uint32_t old_block_size = old_header ? old_header->size : 0;

    if (new_size == 0) {
        if (old_header) {
            s_lua_memory_used -= old_block_size;
            hb_os_free(old_header);
        }
        return NULL;
    }

    if (new_size > NANO_LUA_MEMORY_CAP ||
        old_block_size > s_lua_memory_used ||
        new_size > NANO_LUA_MEMORY_CAP -
                   (s_lua_memory_used - old_block_size) ||
        new_size > 0xffffffffu - sizeof(lua_allocation_header_t))
        return NULL;

    uint32_t block_size = (uint32_t)new_size;
    lua_allocation_header_t *new_header =
        hb_os_alloc((uint32_t)sizeof(*new_header) + block_size);
    if (!new_header) return NULL;
    new_header->size = block_size;

    if (pointer) {
        const char *source = (const char *)pointer;
        char *destination = (char *)(new_header + 1);
        uint32_t copy_size = old_block_size < block_size
            ? old_block_size : block_size;
        for (uint32_t i = 0; i < copy_size; i++)
            destination[i] = source[i];
        hb_os_free(old_header);
    }

    s_lua_memory_used = s_lua_memory_used - old_block_size + block_size;
    return new_header + 1;
}

static void output_refresh(void)
{
    if (!s_output_label) return;
    lv_label_set_text(s_output_label, s_output);
    lv_obj_scroll_to_y(s_output_box, LV_COORD_MAX, LV_ANIM_OFF);
}

static void output_number(uint32_t value)
{
    char digits[12];
    uint32_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value && count < sizeof digits);
    while (count) {
        char digit[2] = { digits[--count], 0 };
        output_text(digit);
    }
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool path_is_forbidden_char(char c)
{
    return (uint8_t)c < 0x20 || c == 0x7f || c == ':' || c == '"' ||
           c == '<' || c == '>' || c == '|' || c == '?' || c == '*';
}

static bool resolve_path(const char *input, char *fs_path, char *display_path)
{
    char raw[PATH_CAP];
    uint32_t raw_len = 0;
    const char *part;
    int depth = 0;

    raw[0] = 0;
    if (input[0] == '/') {
        uint32_t root_len = text_length(SHELL_ROOT);
        bool root_prefix = text_starts_with(input, SHELL_ROOT) &&
            (input[root_len] == 0 || input[root_len] == '/');
        part = root_prefix ? input + root_len : input + 1;
        while (*part == '/') part++;
        if (!append_bytes(raw, &raw_len, sizeof raw, part, text_length(part)))
            return false;
    } else {
        if (!text_equal(s_cwd, "/")) {
            if (!append_bytes(raw, &raw_len, sizeof raw, s_cwd + 1,
                              text_length(s_cwd + 1))) return false;
            if (!append_bytes(raw, &raw_len, sizeof raw, "/", 1)) return false;
        }
        if (!append_bytes(raw, &raw_len, sizeof raw, input, text_length(input)))
            return false;
    }

    part = raw;
    while (*part) {
        char component[PART_CAP];
        uint32_t length = 0;
        while (*part == '/') part++;
        if (!*part) break;
        while (part[length] && part[length] != '/') {
            if (length + 1 >= sizeof component) return false;
            if (path_is_forbidden_char(part[length])) return false;
            component[length] = part[length];
            length++;
        }
        component[length] = 0;
        part += length;

        if (text_equal(component, ".") || !length) continue;
        if (text_equal(component, "..")) {
            if (depth) depth--;
            continue;
        }
        if (depth >= MAX_PARTS) return false;
        text_copy(s_parts[depth], component, sizeof s_parts[depth]);
        depth++;
    }

    uint32_t fs_used = 0;
    uint32_t display_used = 0;
    fs_path[0] = 0;
    display_path[0] = 0;
    if (!append_bytes(fs_path, &fs_used, PATH_CAP, SHELL_ROOT,
                      text_length(SHELL_ROOT))) return false;
    if (!append_bytes(display_path, &display_used, PATH_CAP, "/", 1))
        return false;

    for (int i = 0; i < depth; i++) {
        if (!append_bytes(fs_path, &fs_used, PATH_CAP, "/", 1) ||
            !append_bytes(fs_path, &fs_used, PATH_CAP, s_parts[i],
                          text_length(s_parts[i]))) return false;
        if (display_used > 1 &&
            !append_bytes(display_path, &display_used, PATH_CAP, "/", 1))
            return false;
        if (!append_bytes(display_path, &display_used, PATH_CAP, s_parts[i],
                          text_length(s_parts[i]))) return false;
    }
    return true;
}

static bool emit_token(token_t *tokens, int *token_count, token_kind_t kind,
                       const char *text, uint32_t length)
{
    if (*token_count >= MAX_TOKENS || length >= TOKEN_CAP) return false;
    token_t *token = &tokens[(*token_count)++];
    token->kind = kind;
    for (uint32_t i = 0; i < length; i++) token->text[i] = text[i];
    token->text[length] = 0;
    return true;
}

static bool tokenize_into(const char *line, token_t *tokens, int *token_count)
{
    char word[LINE_CAP];
    uint32_t word_length = 0;
    char quote = 0;
    bool escaped = false;
    bool word_started = false;
    *token_count = 0;

    for (uint32_t i = 0; line[i]; i++) {
        char c = line[i];
        if (!quote && !word_started && c == '#') break;
        if (escaped) {
            if (word_length + 1 >= sizeof word) return false;
            word[word_length++] = c;
            word_started = true;
            escaped = false;
            continue;
        }
        if (c == '\\' && quote != '\'') {
            escaped = true;
            word_started = true;
            continue;
        }
        if (!quote && (c == '\'' || c == '"')) {
            quote = c;
            word_started = true;
            continue;
        }
        if (quote && c == quote) {
            quote = 0;
            continue;
        }
        if (!quote && (is_space(c) || c == ';' || c == '>' ||
                       c == '|' || c == '<' || c == '&')) {
            if (word_started) {
                if (!emit_token(tokens, token_count, TOKEN_WORD, word,
                                word_length)) return false;
                word_length = 0;
                word_started = false;
            }
            if (is_space(c)) continue;
            if (c == ';') {
                if (!emit_token(tokens, token_count, TOKEN_SEMICOLON, ";", 1))
                    return false;
            } else if (c == '>') {
                if (line[i + 1] == '>') {
                    if (!emit_token(tokens, token_count, TOKEN_APPEND, ">>", 2))
                        return false;
                    i++;
                } else if (!emit_token(tokens, token_count, TOKEN_REDIRECT,
                                       ">", 1)) {
                    return false;
                }
            } else if (!emit_token(tokens, token_count, TOKEN_UNSUPPORTED,
                                   &line[i], 1)) {
                return false;
            }
            continue;
        }
        if (word_length + 1 >= sizeof word) return false;
        word[word_length++] = c;
        word_started = true;
    }
    if (escaped || quote) return false;
    if (word_started &&
        !emit_token(tokens, token_count, TOKEN_WORD, word, word_length))
        return false;
    return true;
}

static bool token_is_word(const token_t *token, const char *text)
{
    return token->kind == TOKEN_WORD && text_equal(token->text, text);
}

static void number_to_text(uint32_t value, char *text, uint32_t capacity)
{
    char digits[12];
    uint32_t count = 0;
    uint32_t used = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value && count < sizeof digits);
    while (count && used + 1 < capacity)
        text[used++] = digits[--count];
    if (capacity) text[used] = 0;
}

static bool variable_name_valid(const char *name)
{
    if (!name[0] || !((name[0] >= 'a' && name[0] <= 'z') ||
                      (name[0] >= 'A' && name[0] <= 'Z') ||
                      name[0] == '_')) return false;
    for (uint32_t i = 1; name[i]; i++) {
        if (!((name[i] >= 'a' && name[i] <= 'z') ||
              (name[i] >= 'A' && name[i] <= 'Z') ||
              (name[i] >= '0' && name[i] <= '9') ||
              name[i] == '_')) return false;
    }
    return true;
}

static bool set_variable(const char *name, const char *value)
{
    if (!variable_name_valid(name) ||
        text_length(name) >= VARIABLE_NAME_CAP ||
        text_length(value) >= VARIABLE_VALUE_CAP) return false;
    variable_t *available = NULL;
    for (int i = 0; i < MAX_VARIABLES; i++) {
        if (s_variables[i].used && text_equal(s_variables[i].name, name)) {
            available = &s_variables[i];
            break;
        }
        if (!s_variables[i].used && !available) available = &s_variables[i];
    }
    if (!available) return false;
    available->used = true;
    text_copy(available->name, name, sizeof available->name);
    text_copy(available->value, value, sizeof available->value);
    return true;
}

static void unset_variable(const char *name)
{
    for (int i = 0; i < MAX_VARIABLES; i++) {
        if (s_variables[i].used && text_equal(s_variables[i].name, name)) {
            s_variables[i].used = false;
            s_variables[i].name[0] = 0;
            s_variables[i].value[0] = 0;
        }
    }
}

static bool variable_value(const char *name, char *value, uint32_t capacity)
{
    if (!capacity) return false;
    value[0] = 0;
    if (text_equal(name, "?")) {
        number_to_text((uint32_t)s_last_status, value, capacity);
        return true;
    }
    if (text_equal(name, "#")) {
        int argc = s_script_depth
            ? s_script_frames[s_script_depth - 1].argc : 0;
        number_to_text((uint32_t)argc, value, capacity);
        return true;
    }
    if (text_equal(name, "0") && s_script_depth) {
        text_copy(value, s_script_frames[s_script_depth - 1].name, capacity);
        return true;
    }
    if (name[0] >= '1' && name[0] <= '9' && !name[1] && s_script_depth) {
        script_frame_t *frame = &s_script_frames[s_script_depth - 1];
        int index = name[0] - '1';
        if (index < frame->argc)
            text_copy(value, frame->argv[index], capacity);
        return true;
    }
    if (text_equal(name, "@") || text_equal(name, "*")) {
        if (s_script_depth) {
            script_frame_t *frame = &s_script_frames[s_script_depth - 1];
            uint32_t used = 0;
            for (int i = 0; i < frame->argc; i++) {
                if (i && !append_bytes(value, &used, capacity, " ", 1))
                    return false;
                if (!append_bytes(value, &used, capacity, frame->argv[i],
                                  text_length(frame->argv[i]))) return false;
            }
        }
        return true;
    }
    for (int i = 0; i < MAX_VARIABLES; i++) {
        if (s_variables[i].used && text_equal(s_variables[i].name, name)) {
            text_copy(value, s_variables[i].value, capacity);
            return true;
        }
    }
    return true;
}

static bool capture_command(const char *command, char *output,
                            uint32_t capacity)
{
    token_t tokens[MAX_TOKENS];
    int count = 0;
    if (!tokenize_into(command, tokens, &count) || !count ||
        tokens[0].kind != TOKEN_WORD) return false;
    output[0] = 0;
    if (token_is_word(&tokens[0], "pwd") && count == 1) {
        text_copy(output, s_cwd, capacity);
        return true;
    }
    if (token_is_word(&tokens[0], "uname")) {
        if (count == 1 || (count == 2 &&
            (token_is_word(&tokens[1], "-s") ||
             token_is_word(&tokens[1], "-r")))) {
            text_copy(output, "NanoOS", capacity);
            return true;
        }
        if (count == 2 && token_is_word(&tokens[1], "-m")) {
            text_copy(output, "iPod nano 7", capacity);
            return true;
        }
        if (count == 2 && token_is_word(&tokens[1], "-a")) {
            text_copy(output, "NanoOS iPod nano 7 iPodLua", capacity);
            return true;
        }
    }
    if (token_is_word(&tokens[0], "uptime") && count <= 2) {
        uint32_t seconds = hb_time_uptime_ms() / 1000;
        uint32_t used = 0;
        char number[12];
        if (count == 2 && !token_is_word(&tokens[1], "-p")) return false;
        if (!append_bytes(output, &used, capacity, "up ", 3)) return false;
        number_to_text(seconds, number, sizeof number);
        return append_bytes(output, &used, capacity, number,
                            text_length(number)) &&
               append_bytes(output, &used, capacity, " seconds", 8);
    }
    return false;
}

static bool expand_line(const char *line, char *expanded, uint32_t capacity)
{
    uint32_t used = 0;
    char quote = 0;
    expanded[0] = 0;
    for (uint32_t i = 0; line[i]; i++) {
        char c = line[i];
        if (c == '\\' && quote != '\'') {
            if (!line[i + 1] ||
                !append_bytes(expanded, &used, capacity, line + i, 2))
                return false;
            i++;
            continue;
        }
        if ((c == '\'' || c == '"') && (!quote || quote == c)) {
            quote = quote ? 0 : c;
            if (!append_bytes(expanded, &used, capacity, &c, 1)) return false;
            continue;
        }
        if (c != '$' || quote == '\'') {
            if (!append_bytes(expanded, &used, capacity, &c, 1)) return false;
            continue;
        }

        if (line[i + 1] == '(') {
            char command[LINE_CAP];
            char value[VARIABLE_VALUE_CAP];
            uint32_t command_length = 0;
            uint32_t end = i + 2;
            while (line[end] && line[end] != ')') {
                if (command_length + 1 >= sizeof command) return false;
                command[command_length++] = line[end++];
            }
            if (line[end] != ')') return false;
            command[command_length] = 0;
            if (!capture_command(command, value, sizeof value)) return false;
            uint32_t value_length = text_length(value);
            while (value_length && value[value_length - 1] == '\n')
                value[--value_length] = 0;
            if (!append_bytes(expanded, &used, capacity, value,
                              value_length)) return false;
            i = end;
            continue;
        }

        char name[VARIABLE_NAME_CAP];
        uint32_t name_length = 0;
        if (line[i + 1] == '{') {
            i += 2;
            while (line[i] && line[i] != '}' &&
                   name_length + 1 < sizeof name)
                name[name_length++] = line[i++];
            if (line[i] != '}') return false;
        } else if (line[i + 1] == '?' || line[i + 1] == '#' ||
                   line[i + 1] == '@' || line[i + 1] == '*' ||
                   (line[i + 1] >= '0' && line[i + 1] <= '9')) {
            name[name_length++] = line[++i];
        } else if ((line[i + 1] >= 'a' && line[i + 1] <= 'z') ||
                   (line[i + 1] >= 'A' && line[i + 1] <= 'Z') ||
                   line[i + 1] == '_') {
            i++;
            while ((line[i] >= 'a' && line[i] <= 'z') ||
                   (line[i] >= 'A' && line[i] <= 'Z') ||
                   (line[i] >= '0' && line[i] <= '9') ||
                   line[i] == '_') {
                if (name_length + 1 >= sizeof name) return false;
                name[name_length++] = line[i++];
            }
            i--;
        } else {
            if (!append_bytes(expanded, &used, capacity, "$", 1)) return false;
            continue;
        }
        name[name_length] = 0;

        char value[VARIABLE_VALUE_CAP];
        if (!variable_value(name, value, sizeof value)) return false;
        if (!append_bytes(expanded, &used, capacity, value, text_length(value)))
            return false;
    }
    return quote == 0;
}

static bool path_for_token(const char *arg, char *fs_path, char *display_path)
{
    if (!resolve_path(arg, fs_path, display_path)) {
        output_line("path rejected or too long");
        return false;
    }
    return true;
}

static bool load_file(const char *path, uint32_t *size)
{
    if (!hb_fs_exists(path)) {
        output_line("no such file");
        return false;
    }
    if (hb_fs_is_dir(path)) {
        output_line("is a directory");
        return false;
    }
    uint32_t expected = hb_fs_size(path);
    if (expected >= FILE_CAP) {
        output_line("file too large for the built-in file view/editor");
        return false;
    }
    uint32_t got = hb_fs_read(path, s_file, expected);
    if (got > FILE_CAP - 1) got = FILE_CAP - 1;
    s_file[got] = 0;
    *size = got;
    return true;
}

static void output_file_range(uint32_t start, uint32_t end)
{
    if (start >= end) return;
    uint32_t clean_len = 0;
    for (uint32_t i = start; i < end && clean_len + 1 < sizeof s_clean; i++) {
        uint8_t c = (uint8_t)s_file[i];
        if (c == '\r') continue;
        if (c == '\n' || c == '\t' || (c >= 0x20 && c != 0x7f))
            s_clean[clean_len++] = (char)c;
        else
            s_clean[clean_len++] = '?';
    }
    s_clean[clean_len] = 0;
    output_append(s_clean, clean_len);
    if (!clean_len || s_clean[clean_len - 1] != '\n') output_append("\n", 1);
}

static void command_ls(int argc, const token_t *tokens)
{
    char fs_path[PATH_CAP];
    char display[PATH_CAP];
    hb_dir_t dir;
    char name[PART_CAP];
    bool is_dir = false;
    int entries = 0;

    if (argc > 2) {
        output_line("usage: ls [path]");
        return;
    }
    if (!path_for_token(argc == 2 ? tokens[1].text : s_cwd, fs_path, display))
        return;
    if (!hb_fs_is_dir(fs_path) || !hb_fs_dir_open(&dir, fs_path, false)) {
        output_line("cannot open directory");
        return;
    }
    while (entries < DIR_ENTRY_CAP &&
           hb_fs_dir_next(&dir, name, sizeof name, &is_dir)) {
        if (name[0] == '.' && (text_equal(name, ".") || text_equal(name, "..")))
            continue;
        output_text(name);
        if (is_dir) output_text("/");
        output_append("\n", 1);
        entries++;
    }
    hb_fs_dir_close(&dir);
    if (!entries) output_line("(empty)");
    if (entries == DIR_ENTRY_CAP) output_line("[listing capped at 64 entries]");
}

static void command_cat(int argc, const token_t *tokens)
{
    char fs_path[PATH_CAP];
    char display[PATH_CAP];
    uint32_t size;
    if (argc != 2) {
        output_line("usage: cat file");
        return;
    }
    if (!path_for_token(tokens[1].text, fs_path, display)) return;
    if (load_file(fs_path, &size)) output_file_range(0, size);
}

static bool parse_count(const char *text, uint32_t *value)
{
    uint32_t result = 0;
    if (!*text) return false;
    for (uint32_t i = 0; text[i]; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
        result = result * 10 + (uint32_t)(text[i] - '0');
        if (result > 99) return false;
    }
    *value = result;
    return true;
}

static void command_head_tail(int argc, const token_t *tokens, bool tail)
{
    char fs_path[PATH_CAP];
    char display[PATH_CAP];
    uint32_t lines = 10;
    uint32_t size;
    int path_arg = 1;

    if (argc == 4 && token_is_word(&tokens[1], "-n")) {
        if (!parse_count(tokens[2].text, &lines)) {
            output_line("line count must be between 0 and 99");
            return;
        }
        path_arg = 3;
    } else if (argc != 2) {
        output_line("usage: head|tail [-n count] file");
        return;
    }
    if (!path_for_token(tokens[path_arg].text, fs_path, display)) return;
    if (!load_file(fs_path, &size)) return;
    if (!tail) {
        uint32_t seen = 0;
        uint32_t end = size;
        for (uint32_t i = 0; i < size; i++) {
            if (s_file[i] == '\n' && ++seen >= lines) {
                end = i + 1;
                break;
            }
        }
        if (lines == 0) end = 0;
        output_file_range(0, end);
    } else {
        uint32_t start = 0;
        uint32_t seen = 0;
        if (lines == 0) {
            start = size;
        } else {
            for (uint32_t i = size; i > 0; i--) {
                if (s_file[i - 1] == '\n' && i != size) {
                    if (++seen == lines) {
                        start = i;
                        break;
                    }
                }
            }
        }
        output_file_range(start, size);
    }
}

static bool resolve_for_write(const char *arg, char *path, char *display)
{
    if (!path_for_token(arg, path, display)) return false;
    if (text_equal(display, "/")) {
        output_line("operation not allowed on sandbox root");
        return false;
    }
    return true;
}

static void command_cd(int argc, const token_t *tokens)
{
    char fs_path[PATH_CAP];
    char display[PATH_CAP];
    if (argc > 2) {
        output_line("usage: cd [directory]");
        return;
    }
    if (!path_for_token(argc == 1 ? "/" : tokens[1].text, fs_path, display))
        return;
    if (!hb_fs_is_dir(fs_path)) {
        output_line("not a directory");
        return;
    }
    text_copy(s_cwd, display, sizeof s_cwd);
}

static void command_mkdir(int argc, const token_t *tokens)
{
    char path[PATH_CAP];
    char display[PATH_CAP];
    if (argc != 2) {
        output_line("usage: mkdir directory");
        return;
    }
    if (!resolve_for_write(tokens[1].text, path, display)) return;
    if (hb_fs_mkdir(path)) output_line("directory created");
    else output_line("mkdir failed");
}

static void command_touch(int argc, const token_t *tokens)
{
    char path[PATH_CAP];
    char display[PATH_CAP];
    if (argc != 2) {
        output_line("usage: touch file");
        return;
    }
    if (!resolve_for_write(tokens[1].text, path, display)) return;
    if (hb_fs_exists(path)) {
        output_line("already exists (not truncated)");
        return;
    }
    if (hb_fs_write(path, "", 0)) output_line("file created");
    else output_line("touch failed");
}

static void command_rm(int argc, const token_t *tokens)
{
    char path[PATH_CAP];
    char display[PATH_CAP];
    if (argc != 2) {
        output_line("usage: rm file (directories are not recursive)");
        return;
    }
    if (!resolve_for_write(tokens[1].text, path, display)) return;
    if (!hb_fs_exists(path)) {
        output_line("no such file");
        return;
    }
    if (hb_fs_is_dir(path)) {
        output_line("is a directory; use rmdir for an empty directory");
        return;
    }
    if (hb_fs_remove(path)) output_line("file removed");
    else output_line("rm failed");
}

static void command_rmdir(int argc, const token_t *tokens)
{
    char path[PATH_CAP];
    char display[PATH_CAP];
    if (argc != 2) {
        output_line("usage: rmdir empty-directory");
        return;
    }
    if (!resolve_for_write(tokens[1].text, path, display)) return;
    if (!hb_fs_is_dir(path)) {
        output_line("not a directory");
        return;
    }
    if (hb_fs_rmdir(path)) output_line("directory removed");
    else output_line("rmdir failed (directory may not be empty)");
}

static const char *base_name(const char *path)
{
    uint32_t length = text_length(path);
    while (length && path[length - 1] != '/') length--;
    return path + length;
}

static bool copy_file(const char *source_arg, const char *target_arg,
                      char *source_path, char *target_path)
{
    char source_display[PATH_CAP];
    char target_display[PATH_CAP];
    uint32_t size;
    if (!path_for_token(source_arg, source_path, source_display) ||
        !path_for_token(target_arg, target_path, target_display)) return false;
    if (text_equal(source_display, "/") || !hb_fs_exists(source_path)) {
        output_line("source not found");
        return false;
    }
    if (hb_fs_is_dir(source_path)) {
        output_line("directory copies are not supported");
        return false;
    }
    if (hb_fs_is_dir(target_path)) {
        uint32_t used = text_length(target_path);
        const char *name = base_name(source_display);
        if (used + 1 + text_length(name) >= PATH_CAP) {
            output_line("target path too long");
            return false;
        }
        if (target_path[used - 1] != '/') target_path[used++] = '/';
        text_copy(target_path + used, name, PATH_CAP - used);
    }
    if (hb_fs_exists(target_path)) {
        output_line("target exists; refusing to overwrite");
        return false;
    }
    if (text_equal(source_path, target_path)) {
        output_line("source and target are the same");
        return false;
    }
    if (!load_file(source_path, &size)) return false;
    if (!hb_fs_write(target_path, s_file, size)) {
        output_line("write failed");
        return false;
    }
    return true;
}

static void command_cp_mv(int argc, const token_t *tokens, bool move)
{
    char source[PATH_CAP];
    char target[PATH_CAP];
    if (argc != 3) {
        output_line(move ? "usage: mv file target" : "usage: cp file target");
        return;
    }
    if (!copy_file(tokens[1].text, tokens[2].text, source, target)) return;
    if (move) {
        if (!hb_fs_remove(source)) {
            output_line("copied, but source could not be removed");
            return;
        }
        output_line("file moved");
    } else {
        output_line("file copied");
    }
}

static void command_echo(int end, const token_t *tokens,
                         token_kind_t redirect, const char *target)
{
    uint32_t used = 0;
    int first = 1;
    bool newline = true;
    if (first < end && token_is_word(&tokens[first], "-n")) {
        newline = false;
        first++;
    }
    for (int i = first; i < end; i++) {
        if (tokens[i].kind != TOKEN_WORD) {
            output_line("unsupported echo syntax");
            return;
        }
        if (i > first && !append_bytes(s_file, &used, sizeof s_file, " ", 1)) {
            output_line("text too long");
            return;
        }
        if (!append_bytes(s_file, &used, sizeof s_file, tokens[i].text,
                          text_length(tokens[i].text))) {
            output_line("text too long");
            return;
        }
    }
    if (newline && !append_bytes(s_file, &used, sizeof s_file, "\n", 1)) {
        output_line("text too long");
        return;
    }
    if (redirect == TOKEN_WORD) {
        output_append(s_file, used);
        return;
    }

    char path[PATH_CAP];
    char display[PATH_CAP];
    if (!resolve_for_write(target, path, display)) return;
    if (hb_fs_is_dir(path)) {
        output_line("target is a directory");
        return;
    }
    if (redirect == TOKEN_APPEND && hb_fs_exists(path)) {
        uint32_t old_size;
        for (uint32_t i = 0; i < used; i++) s_clean[i] = s_file[i];
        if (!load_file(path, &old_size)) return;
        if (old_size + used >= sizeof s_file) {
            output_line("file would exceed the 2047 byte limit");
            return;
        }
        for (uint32_t i = 0; i < used; i++) s_file[old_size + i] = s_clean[i];
        used += old_size;
    }
    if (!hb_fs_write(path, s_file, used)) output_line("write failed");
    else output_line("file written");
}

static void command_history(void)
{
    for (int i = 0; i < s_history_count; i++) {
        output_number((uint32_t)(i + 1));
        output_text("  ");
        output_line(s_history[i]);
    }
}

static void command_help(void)
{
    output_line("iPodLua: a compact NanoOS command environment.");
    output_line("Files are confined to /Data/iPodLua (shown as /).");
    output_line("help clear echo printf pwd cd ls cat head tail");
    output_line("mkdir touch rm rmdir cp mv history uname uptime");
    output_line("export unset test sh/source lua microfetch vi selftest exit");
    output_line("Quotes, variables, ;, $(command), > and >> work.");
    output_line("Scripts support basic if/then/else/fi and test.");
    output_line("rm only removes one file; rmdir only removes empty dirs.");
    output_line("cp/mv refuse to overwrite existing files.");
}

static int set_assignment_word(const char *word)
{
    char name[VARIABLE_NAME_CAP];
    uint32_t length = 0;
    while (word[length] && word[length] != '=') {
        if (length + 1 >= sizeof name) return word[length] == '=' ? -1 : 0;
        name[length] = word[length];
        length++;
    }
    if (word[length] != '=') return 0;
    name[length] = 0;
    if (!set_variable(name, word + length + 1)) return -1;
    return 1;
}

static bool test_expression(int argc, const token_t *tokens, int start)
{
    int count = argc - start;
    if (count == 1) return tokens[start].text[0] != 0;
    if (count == 2) {
        const char *op = tokens[start].text;
        const char *value = tokens[start + 1].text;
        if (text_equal(op, "-n")) return value[0] != 0;
        if (text_equal(op, "-z")) return value[0] == 0;
        char path[PATH_CAP];
        char display[PATH_CAP];
        if ((text_equal(op, "-e") || text_equal(op, "-f") ||
             text_equal(op, "-d")) &&
            resolve_path(value, path, display)) {
            bool exists = hb_fs_exists(path);
            if (text_equal(op, "-d")) return exists && hb_fs_is_dir(path);
            if (text_equal(op, "-f")) return exists && !hb_fs_is_dir(path);
            return exists;
        }
    }
    if (count == 3) {
        const char *left = tokens[start].text;
        const char *op = tokens[start + 1].text;
        const char *right = tokens[start + 2].text;
        if (text_equal(op, "=") || text_equal(op, "=="))
            return text_equal(left, right);
        if (text_equal(op, "!=")) return !text_equal(left, right);
    }
    return false;
}

static void command_printf(int argc, const token_t *tokens)
{
    if (argc < 2) {
        output_line("usage: printf format [value ...]");
        return;
    }
    const char *format = tokens[1].text;
    int argument = 2;
    for (uint32_t i = 0; format[i]; i++) {
        if (format[i] == '\\' && format[i + 1]) {
            char escaped = format[++i];
            if (escaped == 'n') output_append("\n", 1);
            else if (escaped == 't') output_append("\t", 1);
            else output_append(&escaped, 1);
        } else if (format[i] == '%' && format[i + 1] == '%') {
            output_append("%", 1);
            i++;
        } else if (format[i] == '%' && format[i + 1] == 's') {
            if (argument < argc) output_text(tokens[argument++].text);
            i++;
        } else if (format[i] == '%' && format[i + 1] == 'd') {
            if (argument < argc) output_text(tokens[argument++].text);
            i++;
        } else {
            output_append(&format[i], 1);
        }
    }
}

static void command_microfetch(void)
{
    char uptime[12];
    char free_heap_kb[12];
    char largest_heap_kb[12];
    number_to_text(hb_time_uptime_ms() / 1000, uptime, sizeof uptime);
    number_to_text(hb_os_heap_free() / 1024, free_heap_kb,
                   sizeof free_heap_kb);
    number_to_text(hb_os_heap_largest() / 1024, largest_heap_kb,
                   sizeof largest_heap_kb);
    output_line("       .--.      iPodLua");
    output_line("      |o_o |     NanoOS");
    output_line("      |:_/ |     Device: iPod nano 7");
    output_line("     //   \\ \\    Shell: iPodLua");
    output_text("    (|     | )   Uptime: ");
    output_text(uptime);
    output_line(" seconds");
    output_line("                  CPU: ARM Cortex-A5 (hardware profile)");
    output_text("                  Free OS heap: ");
    output_text(free_heap_kb);
    output_text(" KB; largest block: ");
    output_text(largest_heap_kb);
    output_line(" KB");
}

static int lua_open_nano_libraries(lua_State *state)
{
    luaL_requiref(state, "_G", luaopen_base, 1);
    lua_pop(state, 1);
    luaL_requiref(state, LUA_TABLIBNAME, luaopen_table, 1);
    lua_pop(state, 1);
    luaL_requiref(state, LUA_STRLIBNAME, luaopen_string, 1);
    lua_pop(state, 1);
    luaL_requiref(state, LUA_MATHLIBNAME, luaopen_math, 1);
    lua_pop(state, 1);
    luaL_requiref(state, LUA_COLIBNAME, luaopen_coroutine, 1);
    lua_pop(state, 1);
    luaL_requiref(state, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    lua_pop(state, 1);
    luaL_requiref(state, LUA_IOLIBNAME, luaopen_io, 1);
    lua_pop(state, 1);
    lua_getglobal(state, "io");
    lua_pushcfunction(state, lua_nano_io_read);
    lua_setfield(state, -2, "read");
    lua_pushcfunction(state, lua_nano_io_tmpfile);
    lua_setfield(state, -2, "tmpfile");
    lua_pop(state, 1);
    luaL_requiref(state, LUA_OSLIBNAME, luaopen_os, 1);
    lua_pop(state, 1);
    lua_getglobal(state, "os");
    lua_pushcfunction(state, lua_nano_os_unavailable);
    lua_setfield(state, -2, "execute");
    lua_pushcfunction(state, lua_nano_os_exit);
    lua_setfield(state, -2, "exit");
    lua_pop(state, 1);
    luaL_requiref(state, LUA_DBLIBNAME, luaopen_debug, 1);
    lua_pop(state, 1);
    luaL_requiref(state, LUA_LOADLIBNAME, luaopen_package, 1);
    lua_pop(state, 1);
    return 0;
}

static void lua_report_error(lua_State *state)
{
    const char *message = lua_tostring(state, -1);
    output_text("lua: ");
    output_line(message ? message : "unknown error");
    lua_pop(state, 1);
}

static bool lua_initialize(lua_State *state)
{
    s_lua_temporary_file_count = 0;
    lua_pushcfunction(state, lua_open_nano_libraries);
    if (lua_pcall(state, 0, 0, 0) != LUA_OK) {
        lua_report_error(state);
        return false;
    }
    return true;
}

static int lua_run_chunk(lua_State *state, const char *source, size_t length,
                         const char *name, int results)
{
    int status = luaL_loadbufferx(state, source, length, name, NULL);
    if (status == LUA_OK)
        status = lua_pcall(state, 0, results, 0);
    return status;
}

static int lua_nano_io_read_continue(lua_State *state, int status,
                                     lua_KContext context)
{
    (void)state;
    (void)status;
    (void)context;
    return 1;
}

static int lua_nano_io_read(lua_State *state)
{
    int arguments = lua_gettop(state);
    if (arguments > 0 &&
        luaL_testudata(state, 1, LUA_FILEHANDLE) != NULL)
        return lua_nano_io_read_file(state, 1, 2, arguments);

    lua_getglobal(state, "io");
    lua_getfield(state, -1, "input");
    lua_call(state, 0, 1);
    int input_index = lua_absindex(state, -1);
    lua_getglobal(state, "io");
    lua_getfield(state, -1, "stdin");
    bool is_stdin = lua_rawequal(state, input_index, -1);
    lua_pop(state, 1);
    lua_remove(state, -1);
    lua_remove(state, -2);
    input_index = lua_absindex(state, -1);
    if (!is_stdin)
        return lua_nano_io_read_file(state, input_index, 1, arguments);
    lua_pop(state, 1);

    const char *format = luaL_optstring(state, 1, "*l");
    if (!lua_isyieldable(state))
        return luaL_error(state, "io.read requires a running Lua script");
    if (s_running_lua_thread && state != s_running_lua_thread)
        return luaL_error(state,
                          "keyboard input is only supported by the main script");
    if (lua_gettop(state) > 1)
        return luaL_error(state, "io.read accepts one line format");
    if (!text_equal(format, "*l") && !text_equal(format, "*L") &&
        !text_equal(format, "l") && !text_equal(format, "L"))
        return luaL_error(state, "iPodLua io.read supports line input only");

    s_lua_input_keep_newline =
        text_equal(format, "*L") || text_equal(format, "L");
    s_lua_waiting_input = true;
    if (!s_lua_test_mode) output_text("input> ");
    return lua_yieldk(state, 0, 0, lua_nano_io_read_continue);
}

static int lua_nano_io_read_file(lua_State *state, int file_index,
                                 int first_format, int last_format)
{
    int original_top = lua_gettop(state);
    file_index = lua_absindex(state, file_index);
    lua_getfield(state, file_index, "read");
    lua_pushvalue(state, file_index);
    int arguments = 1;
    for (int i = first_format; i <= last_format; i++) {
        lua_pushvalue(state, i);
        arguments++;
    }
    lua_call(state, arguments, LUA_MULTRET);
    return lua_gettop(state) - original_top;
}

static int lua_nano_os_unavailable(lua_State *state)
{
    (void)state;
    lua_pushnil(state);
    lua_pushliteral(state, "process execution is unavailable on NanoOS");
    lua_pushinteger(state, 1);
    return 3;
}

static int lua_nano_os_exit(lua_State *state)
{
    return luaL_error(state, "os.exit cannot terminate an iPodLua app");
}

int lua_nano_os_tmpname(lua_State *state)
{
    for (uint32_t attempt = 0; attempt < 16; attempt++) {
        char path[PATH_CAP];
        char uptime[12];
        char sequence[12];
        uint32_t used = 0;
        number_to_text(hb_time_uptime_ms(), uptime, sizeof uptime);
        number_to_text(++s_lua_tmp_counter, sequence, sizeof sequence);
        if (!append_bytes(path, &used, sizeof path, SHELL_ROOT,
                          text_length(SHELL_ROOT)) ||
            !append_bytes(path, &used, sizeof path, "/.lua-tmp-", 10) ||
            !append_bytes(path, &used, sizeof path, uptime,
                          text_length(uptime)) ||
            !append_bytes(path, &used, sizeof path, "-", 1) ||
            !append_bytes(path, &used, sizeof path, sequence,
                          text_length(sequence)))
            return luaL_error(state, "temporary path is too long");
        if (!hb_fs_exists(path)) {
            lua_pushstring(state, path);
            return 1;
        }
    }
    return luaL_error(state, "unable to generate a temporary path");
}

static int lua_nano_io_tmpfile(lua_State *state)
{
    if (lua_gettop(state) != 0)
        return luaL_error(state, "io.tmpfile takes no arguments");
    lua_nano_os_tmpname(state);
    int path_index = lua_absindex(state, -1);
    if (s_lua_temporary_file_count >= LUA_TEMP_FILE_CAP)
        return luaL_error(state, "too many open temporary files");

    lua_getglobal(state, "io");
    lua_getfield(state, -1, "open");
    lua_pushvalue(state, path_index);
    lua_pushliteral(state, "w+");
    if (lua_pcall(state, 2, 1, 0) != LUA_OK)
        return lua_error(state);
    if (lua_isnil(state, -1))
        return luaL_error(state, "unable to open temporary file");

    text_copy(s_lua_temporary_files[s_lua_temporary_file_count],
              lua_tostring(state, path_index), PATH_CAP);
    s_lua_popen_streams[s_lua_temporary_file_count] = NULL;
    s_lua_temporary_file_count++;
    return 1;
}

FILE *lua_nano_popen(lua_State *state, const char *command, const char *mode)
{
    char output[PATH_CAP + 16];
    char path[PATH_CAP];
    int original_top = lua_gettop(state);
    if (!text_equal(mode, "r")) {
        luaL_error(state, "io.popen supports read mode only");
        return NULL;
    }
    if (!capture_command(command, output, sizeof output)) {
        luaL_error(state, "io.popen supports only pwd, uname, and uptime");
        return NULL;
    }
    uint32_t output_length = text_length(output);
    if (output_length + 1 >= sizeof output) {
        luaL_error(state, "io.popen output is too large");
        return NULL;
    }
    output[output_length++] = '\n';
    output[output_length] = 0;
    if (s_lua_temporary_file_count >= LUA_TEMP_FILE_CAP) {
        luaL_error(state, "too many open temporary files");
        return NULL;
    }

    lua_nano_os_tmpname(state);
    const char *temporary_path = lua_tostring(state, -1);
    if (!temporary_path || text_length(temporary_path) >= sizeof path) {
        lua_settop(state, original_top);
        luaL_error(state, "temporary path is too long");
        return NULL;
    }
    text_copy(path, temporary_path, sizeof path);
    lua_settop(state, original_top);

    if (!hb_fs_write(path, output, output_length)) {
        hb_fs_remove(path);
        luaL_error(state, "unable to write io.popen output");
        return NULL;
    }
    FILE *stream = fopen(path, "r");
    if (!stream) {
        hb_fs_remove(path);
        luaL_error(state, "unable to open io.popen output");
        return NULL;
    }
    text_copy(s_lua_temporary_files[s_lua_temporary_file_count], path,
              PATH_CAP);
    s_lua_popen_streams[s_lua_temporary_file_count] = stream;
    s_lua_temporary_file_count++;
    return stream;
}

int lua_nano_pclose(lua_State *state, FILE *stream)
{
    (void)state;
    if (!stream) return -1;
    for (int i = 0; i < s_lua_temporary_file_count; i++) {
        if (s_lua_popen_streams[i] == stream) {
            s_lua_popen_streams[i] = NULL;
            if (fclose(stream) != 0 ||
                !hb_fs_remove(s_lua_temporary_files[i]))
                return -1;
            for (int j = i; j + 1 < s_lua_temporary_file_count; j++) {
                text_copy(s_lua_temporary_files[j],
                          s_lua_temporary_files[j + 1], PATH_CAP);
                s_lua_popen_streams[j] = s_lua_popen_streams[j + 1];
            }
            s_lua_temporary_file_count--;
            s_lua_popen_streams[s_lua_temporary_file_count] = NULL;
            s_lua_temporary_files[s_lua_temporary_file_count][0] = 0;
            return 0;
        }
    }
    fclose(stream);
    return -1;
}

static void lua_cleanup_temp_files(void)
{
    for (int i = 0; i < s_lua_temporary_file_count; i++) {
        if (s_lua_popen_streams[i]) {
            fclose(s_lua_popen_streams[i]);
            s_lua_popen_streams[i] = NULL;
        }
        if (!hb_fs_remove(s_lua_temporary_files[i]))
            output_line("Failed to remove a Lua temporary file");
    }
    s_lua_temporary_file_count = 0;
}

static bool test_lua_runtime(void)
{
    static const char source[] =
        "local values = { 19, 23 }; "
        "local function add(a, b) return a + b end; "
        "local path = os.tmpname(); "
        "local file = io.open(path, 'w'); "
        "if not file then return false end; "
        "assert(file:write('NanoOS')); assert(file:close()); "
        "file = assert(io.open(path, 'r')); "
        "local contents = file:read('*a'); assert(file:close()); "
        "assert(os.remove(path)); "
        "local temporary = assert(io.tmpfile()); "
        "assert(temporary:write('temporary')); "
        "assert(temporary:seek('set', 0) == 0); "
        "assert(temporary:read('*a') == 'temporary'); "
        "assert(temporary:close()); "
        "local pipe = assert(io.popen('uname -s')); "
        "local pipe_output = pipe:read('*a'); "
        "local pipe_closed = pipe:close(); "
        "for i = 1, 9 do "
        "local repeated_pipe = assert(io.popen('uname -s')); "
        "assert(repeated_pipe:read('*l') == 'NanoOS'); "
        "assert(repeated_pipe:close()); "
        "end; "
        "assert(not pcall(io.popen, 'sh')); "
        "assert(not pcall(io.popen, 'uname -s; uptime')); "
        "assert(not pcall(io.popen, 'pwd', 'w')); "
        "package.preload.nano_shell_test = function() return 7 end; "
        "return add(values[1], values[2]) == 42 and "
        "contents == 'NanoOS' and "
        "pipe_output == 'NanoOS\\n' and pipe_closed and "
        "require('nano_shell_test') == 7 and "
        "_VERSION == 'Lua 5.4' and type(io) == 'table' and "
        "type(io.popen) == 'function' and type(os) == 'table' and "
        "type(package) == 'table' and "
        "type(debug) == 'table' and type(require) == 'function' and "
        "type(loadfile) == 'function' and type(dofile) == 'function'";
    lua_State *state = lua_newstate(lua_heap_allocator, NULL);
    if (!state) return false;

    bool ok = lua_initialize(state);
    if (ok) {
        ok = lua_run_chunk(state, source, sizeof source - 1,
                           "=selftest", 1) == LUA_OK &&
             lua_toboolean(state, -1);
    }
    if (ok) {
        const uint32_t large_size = FILE_CAP;
        const char suffix[] = "return true";
        char path[PATH_CAP];
        char *large_script = hb_os_alloc(large_size);
        char *loaded_script = NULL;
        uint32_t loaded_size = 0;
        uint32_t top = (uint32_t)lua_gettop(state);
        bool path_ok = lua_nano_os_tmpname(state) == 1;
        if (path_ok) {
            text_copy(path, lua_tostring(state, -1), sizeof path);
            lua_settop(state, (int)top);
        }
        ok = path_ok && large_script != NULL;
        if (ok) {
            for (uint32_t i = 0; i < large_size; i++) large_script[i] = ' ';
            uint32_t suffix_length = (uint32_t)sizeof suffix - 1;
            for (uint32_t i = 0; i < suffix_length; i++)
                large_script[large_size - suffix_length + i] = suffix[i];
            ok = hb_fs_write(path, large_script, large_size);
        }
        if (ok) {
            loaded_script = load_lua_source(path, &loaded_size);
            ok = loaded_script != NULL && loaded_size == large_size &&
                 lua_run_chunk(state, loaded_script, loaded_size,
                               "=large-selftest", 1) == LUA_OK &&
                 lua_toboolean(state, -1);
        }
        if (loaded_script) hb_os_free(loaded_script);
        if (large_script) hb_os_free(large_script);
        if (path_ok) hb_fs_remove(path);
    }
    if (ok) {
        lua_State *thread = lua_newthread(state);
        lua_getglobal(thread, "io");
        lua_getfield(thread, -1, "read");
        lua_remove(thread, -2);
        int result_count = 0;
        s_lua_test_mode = true;
        int status = lua_resume(thread, NULL, 0, &result_count);
        ok = status == LUA_YIELD && s_lua_waiting_input;
        if (ok) {
            lua_pushliteral(thread, "NanoOS");
            status = lua_resume(thread, NULL, 1, &result_count);
            ok = status == LUA_OK && result_count == 1 &&
                 text_equal(lua_tostring(thread, -1), "NanoOS");
        }
        s_lua_test_mode = false;
        s_lua_waiting_input = false;
    }
    lua_close(state);
    lua_cleanup_temp_files();
    return ok && s_lua_memory_used == 0;
}

static void command_lua(int argc, const token_t *tokens)
{
    if (argc == 2 && text_equal(tokens[1].text, "-v")) {
        output_line(LUA_VERSION);
        s_last_status = 0;
        return;
    }
    bool evaluate = argc == 3 && text_equal(tokens[1].text, "-e");
    if (!evaluate && argc != 2) {
        output_line("usage: lua file.lua | lua -e 'code'");
        s_last_status = 2;
        return;
    }
    if (argc >= 2 && text_equal(tokens[1].text, "-e") && !evaluate) {
        output_line("usage: lua -e 'code'");
        s_last_status = 2;
        return;
    }

    const char *source;
    const char *chunk_name;
    size_t source_length;
    uint32_t file_size = 0;
    char *file_source = NULL;
    char path[PATH_CAP];
    char display[PATH_CAP];
    if (evaluate) {
        source = tokens[2].text;
        source_length = text_length(source);
        chunk_name = "=(command line)";
    } else {
        if (!path_for_token(tokens[1].text, path, display)) {
            s_last_status = 1;
            return;
        }
        file_source = load_lua_source(path, &file_size);
        if (!file_source) {
            s_last_status = 1;
            return;
        }
        source = file_source;
        source_length = file_size;
        chunk_name = display;
    }

    s_lua_memory_used = 0;
    lua_State *state = lua_newstate(lua_heap_allocator, NULL);
    if (!state) {
        output_line("Lua allocation failed (256 KiB memory limit)");
        if (file_source) hb_os_free(file_source);
        s_last_status = 1;
        return;
    }
    bool initialized = lua_initialize(state);
    int status = initialized
        ? lua_run_chunk(state, source, source_length, chunk_name, 0)
        : LUA_ERRRUN;
    if (status == LUA_OK) {
        s_last_status = 0;
    } else {
        if (initialized) lua_report_error(state);
        s_last_status = 1;
    }
    lua_close(state);
    lua_cleanup_temp_files();
    if (file_source) hb_os_free(file_source);
    if (s_lua_memory_used != 0) {
        output_line("Lua cleanup left allocated memory");
        s_last_status = 1;
    }
}

static bool test_path(const char *input, const char *expected)
{
    char path[PATH_CAP];
    char display[PATH_CAP];
    return resolve_path(input, path, display) &&
           text_equal(path, expected) &&
           text_starts_with(path, SHELL_ROOT);
}

static bool test_copy_does_not_overwrite(void)
{
    char source_path[PATH_CAP];
    char source_display[PATH_CAP];
    char target_dir[PATH_CAP];
    char target_display[PATH_CAP];
    char target_file[PATH_CAP];
    char target_file_display[PATH_CAP];
    char resolved_source[PATH_CAP];
    char resolved_target[PATH_CAP];
    const char source_contents[] = "source\n";
    const char target_contents[] = "target\n";
    bool created_dir = false;
    bool attempted_source = false;
    bool attempted_target = false;
    bool ok = false;

    if (!resolve_path("/.ipodlua-cp-source", source_path, source_display) ||
        !resolve_path("/.ipodlua-cp-target", target_dir, target_display) ||
        !resolve_path("/.ipodlua-cp-target/.ipodlua-cp-source",
                      target_file, target_file_display) ||
        hb_fs_exists(source_path) || hb_fs_exists(target_dir) ||
        hb_fs_exists(target_file)) return false;

    created_dir = hb_fs_mkdir(target_dir);
    if (created_dir) {
        attempted_source = true;
        ok = hb_fs_write(source_path, source_contents,
                         sizeof source_contents - 1);
    }
    if (ok) {
        attempted_target = true;
        ok = hb_fs_write(target_file, target_contents,
                         sizeof target_contents - 1);
    }
    if (ok) {
        uint32_t size = 0;
        ok = !copy_file(source_display, target_display,
                        resolved_source, resolved_target) &&
             hb_fs_exists(source_path) &&
             load_file(target_file, &size) &&
             size == sizeof target_contents - 1 &&
             text_equal(s_file, target_contents);
    }

    if (attempted_target && hb_fs_exists(target_file) &&
        !hb_fs_remove(target_file)) ok = false;
    if (attempted_source && hb_fs_exists(source_path) &&
        !hb_fs_remove(source_path)) ok = false;
    if (created_dir && !hb_fs_rmdir(target_dir)) ok = false;
    return ok;
}

static void command_script(int argc, const token_t *tokens);

static bool test_shell_script(void)
{
    static const char script[] =
        "#!/bin/sh\n"
        "IPODLUA_SELFTEST_VALUE=ok\n"
        "if [ \"$IPODLUA_SELFTEST_VALUE\" = \"ok\" ]; then\n"
        "printf 'script:%s\\n' \"$IPODLUA_SELFTEST_VALUE\"\n"
        "else\n"
        "false\n"
        "fi\n";
    char path[PATH_CAP];
    char display[PATH_CAP];
    bool ok = resolve_path("/.ipodlua-selftest.sh", path, display) &&
              !hb_fs_exists(path);
    if (!ok) return false;

    ok = hb_fs_write(path, script, sizeof script - 1);
    if (ok) {
        token_t command[2] = {
            { TOKEN_WORD, "sh" },
            { TOKEN_WORD, "/.ipodlua-selftest.sh" }
        };
        command_script(2, command);
        ok = s_last_status == 0 && text_contains(s_output, "script:ok\n");
    }
    unset_variable("IPODLUA_SELFTEST_VALUE");
    if (hb_fs_exists(path) && !hb_fs_remove(path)) ok = false;
    return ok;
}

static void command_selftest(void)
{
    int passed = 0;
    int failed = 0;
    int test_count = 0;
    bool ok;

    ok = tokenize_into("echo 'two words'; pwd", s_test_tokens, &test_count) &&
         test_count == 4 &&
         token_is_word(&s_test_tokens[0], "echo") &&
         token_is_word(&s_test_tokens[1], "two words") &&
         s_test_tokens[2].kind == TOKEN_SEMICOLON &&
         token_is_word(&s_test_tokens[3], "pwd");
    if (ok) passed++; else failed++;

    ok = tokenize_into("echo x >> file", s_test_tokens, &test_count) &&
         test_count == 4 &&
         s_test_tokens[2].kind == TOKEN_APPEND &&
         token_is_word(&s_test_tokens[3], "file");
    if (ok) passed++; else failed++;

    char expanded[LINE_CAP];
    ok = set_variable("SELFTEST", "ok") &&
         expand_line("printf '%s\\n' \"$SELFTEST\" $(uname -s)",
                     expanded, sizeof expanded) &&
         tokenize_into(expanded, s_test_tokens, &test_count) &&
         test_count == 4 &&
         token_is_word(&s_test_tokens[1], "%s\\n") &&
         token_is_word(&s_test_tokens[2], "ok") &&
         token_is_word(&s_test_tokens[3], "NanoOS");
    unset_variable("SELFTEST");
    if (ok) passed++; else failed++;

    if (test_shell_script()) passed++; else failed++;
    if (test_lua_runtime()) passed++; else failed++;

    ok = test_path("../../outside", "/Data/iPodLua/outside") &&
         test_path("/Data/iPodLua/docs/../file", "/Data/iPodLua/file");
    if (ok) passed++; else failed++;

    char test_path_name[PATH_CAP];
    char display[PATH_CAP];
    ok = resolve_path("/.ipodlua-selftest", test_path_name, display) &&
         !hb_fs_exists(test_path_name);
    if (ok) {
        const char sample[] = "ok\n";
        uint32_t size = 0;
        ok = hb_fs_write(test_path_name, sample, sizeof sample - 1);
        if (ok)
            ok = load_file(test_path_name, &size) &&
                 size == sizeof sample - 1 &&
                 s_file[0] == 'o' && s_file[1] == 'k' && s_file[2] == '\n';
        if (hb_fs_exists(test_path_name)) {
            bool removed = hb_fs_remove(test_path_name);
            if (!removed) ok = false;
        }
    }
    if (ok) passed++; else failed++;

    if (test_copy_does_not_overwrite()) passed++; else failed++;

    output_text("selftest: ");
    output_number((uint32_t)passed);
    output_text(" passed, ");
    output_number((uint32_t)failed);
    output_line(" failed");
}

static bool parse_line(const char *line);
static void command_vi(int argc, const token_t *tokens);

static bool path_is_sh_script(const char *path)
{
    uint32_t length = text_length(path);
    return length >= 3 && path[length - 3] == '.' &&
           path[length - 2] == 's' && path[length - 1] == 'h';
}

static bool script_if_condition(const char *line, char *condition,
                                uint32_t capacity)
{
    const char *expression = line + 3;
    uint32_t length = text_length(expression);
    if (length >= 6 && text_equal(expression + length - 6, "; then")) {
        length -= 6;
    } else if (length >= 5 &&
               text_equal(expression + length - 5, " then")) {
        length -= 5;
    }
    if (!length || length >= capacity) return false;
    for (uint32_t i = 0; i + 6 <= length; i++) {
        if (expression[i] == ';' && expression[i + 1] == ' ' &&
            expression[i + 2] == 't' && expression[i + 3] == 'h' &&
            expression[i + 4] == 'e' && expression[i + 5] == 'n')
            return false;
    }
    for (uint32_t i = 0; i < length; i++) condition[i] = expression[i];
    while (length && is_space(condition[length - 1])) length--;
    condition[length] = 0;
    return length != 0;
}

static void command_script(int argc, const token_t *tokens)
{
    char path[PATH_CAP];
    char display[PATH_CAP];
    uint32_t size = 0;
    if (argc < 2) {
        output_line("usage: sh script.sh [argument ...]");
        return;
    }
    if (argc - 2 > MAX_SCRIPT_ARGS) {
        output_line("too many script arguments");
        return;
    }
    if (!path_for_token(tokens[1].text, path, display)) return;
    if (!path_is_sh_script(display)) {
        output_line("script filename must end in .sh");
        return;
    }
    if (s_script_depth >= MAX_SCRIPT_DEPTH) {
        output_line("script nesting limit reached");
        return;
    }
    if (!load_file(path, &size)) return;

    script_frame_t *frame = &s_script_frames[s_script_depth];
    text_copy(frame->source, s_file, sizeof frame->source);
    text_copy(frame->name, display, sizeof frame->name);
    frame->argc = argc - 2;
    frame->if_depth = 0;
    frame->active = true;
    for (int i = 0; i < frame->argc; i++)
        text_copy(frame->argv[i], tokens[i + 2].text,
                  sizeof frame->argv[i]);

    s_script_depth++;
    uint32_t cursor = 0;
    bool ok = true;
    while (cursor < size) {
        char line[LINE_CAP];
        uint32_t line_length = 0;
        while (cursor < size && frame->source[cursor] != '\n') {
            if (line_length + 1 >= sizeof line) {
                ok = false;
                break;
            }
            if (frame->source[cursor] != '\r')
                line[line_length++] = frame->source[cursor];
            cursor++;
        }
        if (cursor < size && frame->source[cursor] == '\n') cursor++;
        line[line_length] = 0;
        if (!ok) break;

        uint32_t first = 0;
        while (is_space(line[first])) first++;
        if (first) text_copy(line, line + first, sizeof line);
        uint32_t trimmed = text_length(line);
        while (trimmed && is_space(line[trimmed - 1]))
            line[--trimmed] = 0;
        if (!line[0] || line[0] == '#') continue;

        if (text_starts_with(line, "if ")) {
            if (frame->if_depth >= MAX_SCRIPT_IF_DEPTH) {
                ok = false;
                break;
            }
            int index = frame->if_depth++;
            frame->if_parent_active[index] = frame->active;
            frame->if_else_seen[index] = false;
            bool condition = false;
            if (frame->active) {
                char expression[LINE_CAP];
                if (!script_if_condition(line, expression, sizeof expression) ||
                    !parse_line(expression)) {
                    ok = false;
                    break;
                }
                condition = s_last_status == 0;
            }
            frame->if_condition[index] = condition;
            frame->active = frame->if_parent_active[index] && condition;
            continue;
        }
        if (text_equal(line, "then")) continue;
        if (text_equal(line, "else")) {
            if (!frame->if_depth ||
                frame->if_else_seen[frame->if_depth - 1]) {
                ok = false;
                break;
            }
            int index = frame->if_depth - 1;
            frame->if_else_seen[index] = true;
            frame->active = frame->if_parent_active[index] &&
                            !frame->if_condition[index];
            continue;
        }
        if (text_equal(line, "fi")) {
            if (!frame->if_depth) {
                ok = false;
                break;
            }
            frame->active = frame->if_parent_active[--frame->if_depth];
            continue;
        }
        if (!frame->active) continue;
        if (!parse_line(line)) {
            ok = false;
            break;
        }
    }
    if (frame->if_depth) ok = false;
    s_script_depth--;
    if (!ok) {
        s_last_status = 2;
        output_line("script stopped: line too long or invalid syntax");
    }
}

static bool parse_line(const char *line)
{
    char expanded[LINE_CAP];
    token_t *parsed_tokens = s_parse_tokens[s_script_depth];
    int parsed_count = 0;
    if (!expand_line(line, expanded, sizeof expanded) ||
        !tokenize_into(expanded, parsed_tokens, &parsed_count)) {
        output_line("syntax error or command too long");
        s_last_status = 2;
        return false;
    }
    int start = 0;
    for (int i = 0; i <= parsed_count; i++) {
        if (i == parsed_count ||
            parsed_tokens[i].kind == TOKEN_SEMICOLON) {
            if (i > start) {
                int count = i - start;
                token_t *tokens = &parsed_tokens[start];
                int redirect_at = -1;
                token_kind_t redirect_kind = TOKEN_WORD;
                bool unsupported = false;
                s_last_status = 0;
                for (int k = 0; k < count; k++) {
                    if (tokens[k].kind == TOKEN_UNSUPPORTED) unsupported = true;
                    if (tokens[k].kind == TOKEN_REDIRECT ||
                        tokens[k].kind == TOKEN_APPEND) {
                        if (redirect_at >= 0) unsupported = true;
                        redirect_at = k;
                        redirect_kind = tokens[k].kind;
                    }
                }
                if (unsupported) {
                    output_line("unsupported shell syntax");
                    s_last_status = 2;
                } else if (redirect_at >= 0) {
                    if (!token_is_word(&tokens[0], "echo") ||
                        redirect_at + 2 != count ||
                        tokens[redirect_at + 1].kind != TOKEN_WORD) {
                        output_line("only echo supports > or >>");
                        s_last_status = 2;
                    } else {
                        command_echo(redirect_at, tokens, redirect_kind,
                                    tokens[redirect_at + 1].text);
                    }
                } else if (tokens[0].kind != TOKEN_WORD) {
                    output_line("syntax error");
                    s_last_status = 2;
                } else {
                    int argc = count;
                    const char *cmd = tokens[0].text;
                    int assignment = argc == 1
                        ? set_assignment_word(tokens[0].text) : 0;
                    if (assignment < 0) {
                        output_line("invalid or full variable assignment");
                        s_last_status = 1;
                    } else if (assignment > 0) {
                        s_last_status = 0;
                    } else if (text_equal(cmd, "help")) {
                        command_help();
                    } else if (text_equal(cmd, "true")) {
                        s_last_status = 0;
                    } else if (text_equal(cmd, "false")) {
                        s_last_status = 1;
                    } else if (text_equal(cmd, "export")) {
                        if (argc != 2 || set_assignment_word(tokens[1].text) != 1) {
                            output_line("usage: export NAME=value");
                            s_last_status = 1;
                        }
                    } else if (text_equal(cmd, "unset")) {
                        if (argc < 2) {
                            output_line("usage: unset NAME ...");
                            s_last_status = 1;
                        } else {
                            for (int k = 1; k < argc; k++)
                                unset_variable(tokens[k].text);
                        }
                    } else if (text_equal(cmd, "printf")) {
                        command_printf(argc, tokens);
                    } else if (text_equal(cmd, "microfetch")) {
                        if (argc != 1) output_line("usage: microfetch");
                        else command_microfetch();
                    } else if (text_equal(cmd, "lua")) {
                        command_lua(argc, tokens);
                    } else if (text_equal(cmd, "vi")) {
                        if (argc != 2) output_line("usage: vi file");
                        else command_vi(argc, tokens);
                    } else if (text_equal(cmd, "sh") ||
                               text_equal(cmd, "source") ||
                               text_equal(cmd, ".")) {
                        command_script(argc, tokens);
                    } else if (text_equal(cmd, "test")) {
                        s_last_status = test_expression(argc, tokens, 1) ? 0 : 1;
                    } else if (text_equal(cmd, "[")) {
                        if (argc < 2 || !token_is_word(&tokens[argc - 1], "]")) {
                            output_line("missing ]");
                            s_last_status = 2;
                        } else {
                            s_last_status = test_expression(argc - 1, tokens, 1)
                                ? 0 : 1;
                        }
                    } else if (text_equal(cmd, "clear")) s_output[0] = 0;
                    else if (text_equal(cmd, "echo"))
                        command_echo(argc, tokens, TOKEN_WORD, NULL);
                    else if (text_equal(cmd, "pwd")) {
                        if (argc != 1) output_line("usage: pwd");
                        else output_line(s_cwd);
                    } else if (text_equal(cmd, "cd"))
                        command_cd(argc, tokens);
                    else if (text_equal(cmd, "ls"))
                        command_ls(argc, tokens);
                    else if (text_equal(cmd, "cat"))
                        command_cat(argc, tokens);
                    else if (text_equal(cmd, "head"))
                        command_head_tail(argc, tokens, false);
                    else if (text_equal(cmd, "tail"))
                        command_head_tail(argc, tokens, true);
                    else if (text_equal(cmd, "mkdir"))
                        command_mkdir(argc, tokens);
                    else if (text_equal(cmd, "touch"))
                        command_touch(argc, tokens);
                    else if (text_equal(cmd, "rm"))
                        command_rm(argc, tokens);
                    else if (text_equal(cmd, "rmdir"))
                        command_rmdir(argc, tokens);
                    else if (text_equal(cmd, "cp"))
                        command_cp_mv(argc, tokens, false);
                    else if (text_equal(cmd, "mv"))
                        command_cp_mv(argc, tokens, true);
                    else if (text_equal(cmd, "history")) {
                        if (argc != 1) output_line("usage: history");
                        else command_history();
                    } else if (text_equal(cmd, "uname")) {
                        if (argc == 1 || (argc == 2 &&
                            (token_is_word(&tokens[1], "-s") ||
                             token_is_word(&tokens[1], "-r"))))
                            output_line("NanoOS");
                        else if (argc == 2 && token_is_word(&tokens[1], "-m"))
                            output_line("iPod nano 7");
                        else if (argc == 2 && token_is_word(&tokens[1], "-a"))
                            output_line("NanoOS iPod nano 7 iPodLua");
                        else {
                            output_line("usage: uname [-s|-r|-m|-a]");
                            s_last_status = 1;
                        }
                    } else if (text_equal(cmd, "uptime")) {
                        if (argc > 2 || (argc == 2 &&
                            !token_is_word(&tokens[1], "-p"))) {
                            output_line("usage: uptime [-p]");
                            s_last_status = 1;
                        }
                        else {
                            output_text("up ");
                            output_number(hb_time_uptime_ms() / 1000);
                            output_line(" seconds");
                        }
                    } else if (text_equal(cmd, "selftest")) {
                        if (argc != 1) output_line("usage: selftest");
                        else command_selftest();
                    } else if (text_equal(cmd, "exit")) {
                        output_line("Tap Home to close iPodLua.");
                    } else {
                        output_text("command not found: ");
                        output_line(cmd);
                        s_last_status = 127;
                    }
                }
            }
            start = i + 1;
        }
    }
    return true;
}

static void history_push(const char *line)
{
    if (!*line) return;
    if (s_history_count == HISTORY_CAP) {
        for (int i = 1; i < HISTORY_CAP; i++)
            text_copy(s_history[i - 1], s_history[i], LINE_CAP);
        s_history_count--;
    }
    text_copy(s_history[s_history_count++], line, LINE_CAP);
    s_history_pos = s_history_count;
}

static void update_prompt(void)
{
    uint32_t used = 0;
    s_prompt_text[0] = 0;
    if (!append_bytes(s_prompt_text, &used, sizeof s_prompt_text, s_cwd,
                      text_length(s_cwd))) return;
    if (!append_bytes(s_prompt_text, &used, sizeof s_prompt_text, " $", 2))
        return;
    lv_label_set_text(s_prompt, s_prompt_text);
}

static void history_up(lv_event_t *event)
{
    (void)event;
    if (s_history_pos > 0) s_history_pos--;
    lv_textarea_set_text(s_input,
        s_history_pos < s_history_count ? s_history[s_history_pos] : "");
    lv_textarea_set_cursor_pos(s_input, LV_TEXTAREA_CURSOR_LAST);
}

static void history_down(lv_event_t *event)
{
    (void)event;
    if (s_history_pos < s_history_count) s_history_pos++;
    lv_textarea_set_text(s_input,
        s_history_pos < s_history_count ? s_history[s_history_pos] : "");
    lv_textarea_set_cursor_pos(s_input, LV_TEXTAREA_CURSOR_LAST);
}

static void command_ready(lv_event_t *event)
{
    (void)event;
    text_copy(s_input_copy, lv_textarea_get_text(s_input), sizeof s_input_copy);
    if (*s_input_copy) {
        output_text(s_cwd);
        output_text(" $ ");
        output_line(s_input_copy);
        history_push(s_input_copy);
        parse_line(s_input_copy);
        update_prompt();
        output_refresh();
    }
    lv_textarea_set_text(s_input, "");
    s_history_pos = s_history_count;
}

static lv_obj_t *make_button(lv_obj_t *parent, const char *label,
                            lv_coord_t x, lv_event_cb_t callback)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, 30, 23);
    lv_obj_align(button, LV_ALIGN_TOP_LEFT, x, 203);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x23472e), 0);
    lv_obj_set_style_border_width(button, 0, 0);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *text = lv_label_create(button);
    lv_label_set_text(text, label);
    lv_obj_center(text);
    return button;
}

static void editor_status(const char *text)
{
    lv_label_set_text(s_editor_status, text);
}

static void editor_set_insert_mode(bool insert)
{
    s_editor_insert_mode = insert;
    lv_keyboard_set_textarea(s_editor_keyboard,
        insert ? s_editor_textarea : s_editor_command);
    lv_textarea_set_text(s_editor_command, "");
    editor_status(insert ? "-- INSERT --" :
                  "NORMAL: h j k l  i  :w :q");
}

static void editor_save(void)
{
    const char *text = lv_textarea_get_text(s_editor_textarea);
    uint32_t length = text_length(text);
    if (length > EDITOR_MAX) {
        editor_status("File exceeds editor size limit");
        return;
    }
    if (!hb_fs_write(s_editor_path, text, length)) {
        editor_status("Write failed");
        return;
    }
    s_editor_dirty = false;
    editor_status("Written");
}

static void editor_close(bool force)
{
    if (s_editor_dirty && !force) {
        editor_status("Unsaved: use :wq or :q!");
        return;
    }
    lv_screen_load(s_main_screen);
    output_text("vi ");
    output_text(s_editor_name);
    output_line(" closed");
    output_refresh();
}

static void editor_delete_range(uint32_t start, uint32_t end)
{
    const char *text = lv_textarea_get_text(s_editor_textarea);
    uint32_t length = text_length(text);
    if (start > length) start = length;
    if (end > length) end = length;
    if (end < start) end = start;
    uint32_t used = 0;
    for (uint32_t i = 0; i < start; i++) s_clean[used++] = text[i];
    for (uint32_t i = end; i < length; i++) s_clean[used++] = text[i];
    s_clean[used] = 0;
    lv_textarea_set_text(s_editor_textarea, s_clean);
    lv_textarea_set_cursor_pos(s_editor_textarea, start);
    s_editor_dirty = true;
}

static void editor_move_vertical(bool down)
{
    const char *text = lv_textarea_get_text(s_editor_textarea);
    uint32_t length = text_length(text);
    uint32_t cursor = lv_textarea_get_cursor_pos(s_editor_textarea);
    if (cursor > length) cursor = length;
    uint32_t start = cursor;
    while (start && text[start - 1] != '\n') start--;
    uint32_t column = cursor - start;
    uint32_t target;
    if (down) {
        uint32_t end = cursor;
        while (end < length && text[end] != '\n') end++;
        if (end == length) return;
        target = end + 1;
        uint32_t next_end = target;
        while (next_end < length && text[next_end] != '\n') next_end++;
        target += column;
        if (target > next_end) target = next_end;
    } else {
        if (!start) return;
        uint32_t previous_end = start - 1;
        uint32_t previous_start = previous_end;
        while (previous_start && text[previous_start - 1] != '\n')
            previous_start--;
        target = previous_start + column;
        if (target > previous_end) target = previous_end;
    }
    lv_textarea_set_cursor_pos(s_editor_textarea, target);
}

static void editor_normal_command(const char *command)
{
    const char *text = lv_textarea_get_text(s_editor_textarea);
    uint32_t length = text_length(text);
    uint32_t cursor = lv_textarea_get_cursor_pos(s_editor_textarea);
    if (cursor > length) cursor = length;

    if (text_equal(command, "i")) {
        editor_set_insert_mode(true);
    } else if (text_equal(command, ":w")) {
        editor_save();
    } else if (text_equal(command, ":q")) {
        editor_close(false);
    } else if (text_equal(command, ":q!")) {
        editor_close(true);
    } else if (text_equal(command, ":wq")) {
        editor_save();
        if (!s_editor_dirty) editor_close(true);
    } else if (text_equal(command, "h")) {
        if (cursor) lv_textarea_set_cursor_pos(s_editor_textarea, cursor - 1);
    } else if (text_equal(command, "l")) {
        if (cursor < length) lv_textarea_set_cursor_pos(s_editor_textarea, cursor + 1);
    } else if (text_equal(command, "j")) {
        editor_move_vertical(true);
    } else if (text_equal(command, "k")) {
        editor_move_vertical(false);
    } else if (text_equal(command, "0")) {
        while (cursor && text[cursor - 1] != '\n') cursor--;
        lv_textarea_set_cursor_pos(s_editor_textarea, cursor);
    } else if (text_equal(command, "$")) {
        while (cursor < length && text[cursor] != '\n') cursor++;
        lv_textarea_set_cursor_pos(s_editor_textarea, cursor);
    } else if (text_equal(command, "gg")) {
        lv_textarea_set_cursor_pos(s_editor_textarea, 0);
    } else if (text_equal(command, "G")) {
        lv_textarea_set_cursor_pos(s_editor_textarea, length);
    } else if (text_equal(command, "x")) {
        if (cursor < length) editor_delete_range(cursor, cursor + 1);
    } else if (text_equal(command, "dd")) {
        uint32_t start = cursor;
        while (start && text[start - 1] != '\n') start--;
        uint32_t end = cursor;
        while (end < length && text[end] != '\n') end++;
        if (end < length) end++;
        else if (start) start--;
        editor_delete_range(start, end);
    } else if (*command) {
        editor_status("Unknown command");
    }
}

static void editor_keyboard_ready(lv_event_t *event)
{
    (void)event;
    if (s_editor_insert_mode) return;
    char command[LINE_CAP];
    text_copy(command, lv_textarea_get_text(s_editor_command), sizeof command);
    lv_textarea_set_text(s_editor_command, "");
    editor_normal_command(command);
}

static void editor_text_changed(lv_event_t *event)
{
    (void)event;
    if (s_editor_insert_mode) {
        s_editor_dirty = true;
        editor_status("-- INSERT --");
    }
}

static void editor_insert_button(lv_event_t *event)
{
    (void)event;
    editor_set_insert_mode(true);
}

static void editor_escape_button(lv_event_t *event)
{
    (void)event;
    editor_set_insert_mode(false);
}

static void editor_save_button(lv_event_t *event)
{
    (void)event;
    editor_save();
}

static void editor_quit_button(lv_event_t *event)
{
    (void)event;
    editor_close(false);
}

static lv_obj_t *make_editor_button(lv_obj_t *parent, const char *label,
                                    lv_coord_t x, lv_event_cb_t callback)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, 24, 23);
    lv_obj_align(button, LV_ALIGN_TOP_LEFT, x, 3);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x23472e), 0);
    lv_obj_set_style_border_width(button, 0, 0);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *text = lv_label_create(button);
    lv_label_set_text(text, label);
    lv_obj_center(text);
    return button;
}

static void command_vi(int argc, const token_t *tokens)
{
    char display[PATH_CAP];
    uint32_t size = 0;
    if (argc != 2 || !path_for_token(tokens[1].text, s_editor_path, display))
        return;
    if (text_equal(display, "/")) {
        output_line("cannot edit the sandbox root");
        return;
    }
    if (hb_fs_is_dir(s_editor_path)) {
        output_line("cannot edit a directory");
        return;
    }
    if (hb_fs_exists(s_editor_path)) {
        if (!load_file(s_editor_path, &size)) return;
    } else {
        s_file[0] = 0;
    }
    text_copy(s_editor_name, display, sizeof s_editor_name);

    if (!s_editor_screen) {
        s_editor_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_editor_screen, lv_color_hex(0x071009), 0);
        lv_obj_set_style_bg_opa(s_editor_screen, LV_OPA_COVER, 0);

        s_editor_title = lv_label_create(s_editor_screen);
        lv_label_set_long_mode(s_editor_title, LV_LABEL_LONG_DOT);
        lv_obj_set_width(s_editor_title, 126);
        lv_obj_set_style_text_color(s_editor_title, lv_color_hex(0xb7e8bd), 0);
        lv_obj_align(s_editor_title, LV_ALIGN_TOP_LEFT, 6, 5);
        make_editor_button(s_editor_screen, "i", 138, editor_insert_button);
        make_editor_button(s_editor_screen, "Esc", 164, editor_escape_button);
        make_editor_button(s_editor_screen, "w", 190, editor_save_button);
        make_editor_button(s_editor_screen, "q", 216, editor_quit_button);

        s_editor_textarea = lv_textarea_create(s_editor_screen);
        lv_obj_set_size(s_editor_textarea, 228, 188);
        lv_obj_align(s_editor_textarea, LV_ALIGN_TOP_MID, 0, 29);
        lv_textarea_set_max_length(s_editor_textarea, EDITOR_MAX);
        lv_obj_set_style_bg_color(s_editor_textarea, lv_color_hex(0x020603), 0);
        lv_obj_set_style_text_color(s_editor_textarea, lv_color_hex(0xe4f6e5), 0);
        lv_obj_set_style_border_color(s_editor_textarea, lv_color_hex(0x23472e), 0);
        lv_obj_add_event_cb(s_editor_textarea, editor_text_changed,
                            LV_EVENT_VALUE_CHANGED, NULL);

        s_editor_command = lv_textarea_create(s_editor_screen);
        lv_obj_set_size(s_editor_command, 228, 32);
        lv_obj_align(s_editor_command, LV_ALIGN_TOP_MID, 0, 220);
        lv_textarea_set_one_line(s_editor_command, true);
        lv_textarea_set_max_length(s_editor_command, LINE_CAP - 1);
        lv_textarea_set_placeholder_text(s_editor_command, "normal command");
        lv_obj_set_style_bg_color(s_editor_command, lv_color_hex(0x101c12), 0);
        lv_obj_set_style_text_color(s_editor_command, lv_color_hex(0xf0fff1), 0);

        s_editor_status = lv_label_create(s_editor_screen);
        lv_obj_set_width(s_editor_status, 228);
        lv_label_set_long_mode(s_editor_status, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_color(s_editor_status, lv_color_hex(0xb7e8bd), 0);
        lv_obj_align(s_editor_status, LV_ALIGN_TOP_LEFT, 6, 253);

        s_editor_keyboard = lv_keyboard_create(s_editor_screen);
        lv_obj_set_size(s_editor_keyboard, 240, 164);
        lv_obj_align(s_editor_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_keyboard_set_mode(s_editor_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
        lv_obj_add_event_cb(s_editor_keyboard, editor_keyboard_ready,
                            LV_EVENT_READY, NULL);
    }
    lv_label_set_text(s_editor_title, s_editor_name);
    lv_textarea_set_text(s_editor_textarea, s_file);
    s_editor_dirty = false;
    editor_set_insert_mode(false);
    lv_screen_load(s_editor_screen);
}

static bool is_lua_file(const char *name)
{
    uint32_t length = text_length(name);
    if (length < 4) return false;
    const char *extension = name + length - 4;
    return extension[0] == '.' &&
           (extension[1] == 'l' || extension[1] == 'L') &&
           (extension[2] == 'u' || extension[2] == 'U') &&
           (extension[3] == 'a' || extension[3] == 'A');
}

static char *load_lua_source(const char *path, uint32_t *source_size)
{
    if (!hb_fs_exists(path) || hb_fs_is_dir(path)) {
        output_line("Unable to open Lua file");
        return NULL;
    }

    uint32_t size = hb_fs_size(path);
    if (size == 0xffffffffu) {
        output_line("Lua file is too large for this device");
        return NULL;
    }
    char *source = hb_os_alloc(size + 1);
    if (!source) {
        output_line("Not enough memory to read Lua file");
        return NULL;
    }
    if (size && hb_fs_read_chunked(path, source, size) != size) {
        hb_os_free(source);
        output_line("Unable to read Lua file");
        return NULL;
    }
    source[size] = 0;
    *source_size = size;
    return source;
}

static void lua_set_input_visible(bool visible)
{
    if (!s_lua_input || !s_lua_keyboard) return;
    if (visible) {
        lv_obj_set_height(s_output_box, 166);
        lv_obj_clear_flag(s_lua_input, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_lua_keyboard, LV_OBJ_FLAG_HIDDEN);
        lv_keyboard_set_textarea(s_lua_keyboard, s_lua_input);
    } else {
        lv_obj_add_flag(s_lua_input, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_lua_keyboard, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_height(s_output_box, 277);
    }
}

static void lua_finish_run(int status, int result_count)
{
    if (status == LUA_YIELD && s_lua_waiting_input) {
        lua_set_input_visible(true);
        output_refresh();
        return;
    }
    if (status == LUA_YIELD)
        output_line("Script yielded without requesting keyboard input");
    else if (status != LUA_OK)
        lua_report_error(s_running_lua_thread);
    else if (result_count > 0) {
        for (int i = result_count; i > 0; i--) {
            size_t length = 0;
            const char *text = luaL_tolstring(s_running_lua_thread, -i,
                                               &length);
            output_append(text, (uint32_t)length);
            if (i > 1) output_text("\t");
            lua_pop(s_running_lua_thread, 1);
        }
        output_text("\n");
    }

    lua_State *state = s_running_lua_state;
    s_running_lua_state = NULL;
    s_running_lua_thread = NULL;
    s_lua_waiting_input = false;
    lua_close(state);
    lua_cleanup_temp_files();
    lua_nano_fs_set_cwd(SHELL_ROOT);
    lua_set_input_visible(false);
    if (s_lua_memory_used != 0)
        output_line("Lua cleanup left allocated memory");
    if (!s_output[0])
        output_line(status == LUA_OK ? "Script completed with no output"
                                     : "Script failed");
    output_refresh();
}

static void lua_resume_running(int arguments)
{
    int result_count = 0;
    s_lua_waiting_input = false;
    int status = lua_resume(s_running_lua_thread, NULL, arguments,
                            &result_count);
    lua_finish_run(status, result_count);
}

static void lua_input_ready(lv_event_t *event)
{
    (void)event;
    if (!s_running_lua_thread || !s_lua_waiting_input) return;

    char line[LINE_CAP + 1];
    text_copy(line, lv_textarea_get_text(s_lua_input), sizeof line);
    lv_textarea_set_text(s_lua_input, "");
    output_line(line);
    lua_set_input_visible(false);
    uint32_t length = text_length(line);
    if (s_lua_input_keep_newline && length + 1 < sizeof line) {
        line[length++] = '\n';
        line[length] = 0;
    }
    lua_pushlstring(s_running_lua_thread, line, length);
    lua_resume_running(1);
}

static void lua_set_working_directory(const char *path)
{
    char directory[PATH_CAP];
    text_copy(directory, path, sizeof directory);
    uint32_t length = text_length(directory);
    while (length && directory[length - 1] != '/') length--;
    if (length > 1) directory[length - 1] = 0;
    else text_copy(directory, SHELL_ROOT, sizeof directory);
    if (!lua_nano_fs_set_cwd(directory))
        lua_nano_fs_set_cwd(SHELL_ROOT);
}

static bool lua_start_run(const char *source, size_t source_size,
                          const char *chunk_name)
{
    s_lua_memory_used = 0;
    s_running_lua_thread = NULL;
    s_lua_waiting_input = false;
    s_lua_temporary_file_count = 0;
    s_running_lua_state = lua_newstate(lua_heap_allocator, NULL);
    if (!s_running_lua_state) {
        output_line("Lua allocation failed (256 KiB memory limit)");
        return false;
    }

    if (!lua_initialize(s_running_lua_state)) {
        lua_close(s_running_lua_state);
        s_running_lua_state = NULL;
        s_running_lua_thread = NULL;
        lua_cleanup_temp_files();
        if (s_lua_memory_used != 0)
            output_line("Lua cleanup left allocated memory");
        return false;
    }

    s_running_lua_thread = lua_newthread(s_running_lua_state);
    int status = luaL_loadbufferx(s_running_lua_state, source, source_size,
                                  chunk_name, NULL);
    if (status != LUA_OK) {
        lua_report_error(s_running_lua_state);
        lua_close(s_running_lua_state);
        s_running_lua_state = NULL;
        s_running_lua_thread = NULL;
        lua_cleanup_temp_files();
        if (s_lua_memory_used != 0)
            output_line("Lua cleanup left allocated memory");
        return false;
    }
    lua_xmove(s_running_lua_state, s_running_lua_thread, 1);
    lua_resume_running(0);
    return true;
}

static void picker_refresh(void);

static void run_lua_file(const char *path)
{
    s_output[0] = 0;
    lv_label_set_text(s_result_title, path);
    lv_screen_load(s_result_screen);
    lua_set_input_visible(false);

    uint32_t source_size = 0;
    char *source = load_lua_source(path, &source_size);
    if (!source) {
        output_refresh();
        return;
    }
    lua_set_working_directory(path);
    lua_start_run(source, source_size, path);
    hb_os_free(source);
    if (!s_running_lua_state) lua_nano_fs_set_cwd(SHELL_ROOT);
    output_refresh();
}

static void picker_entry_clicked(lv_event_t *event)
{
    const char *path = (const char *)lv_event_get_user_data(event);
    if (!path) return;
    if (hb_fs_is_dir(path)) {
        text_copy(s_picker_path, path, sizeof s_picker_path);
        picker_refresh();
    } else {
        run_lua_file(path);
    }
}

static void picker_parent_clicked(lv_event_t *event)
{
    (void)event;
    uint32_t root_length = text_length(SHELL_ROOT);
    uint32_t length = text_length(s_picker_path);
    if (length <= root_length) return;
    while (length > root_length && s_picker_path[length - 1] != '/') length--;
    if (length <= root_length) {
        text_copy(s_picker_path, SHELL_ROOT, sizeof s_picker_path);
    } else {
        s_picker_path[length - 1] = 0;
    }
    picker_refresh();
}

static void picker_refresh(void)
{
    lv_label_set_text(s_picker_path_label, s_picker_path);
    lv_obj_clean(s_picker_list);
    s_lua_entry_count = 0;

    hb_dir_t dir;
    char name[PART_CAP];
    bool is_dir = false;
    if (!hb_fs_is_dir(s_picker_path) ||
        !hb_fs_dir_open(&dir, s_picker_path, false)) {
        lv_obj_t *label = lv_label_create(s_picker_list);
        lv_label_set_text(label, "Cannot open folder");
        return;
    }

    while (s_lua_entry_count < DIR_ENTRY_CAP &&
           hb_fs_dir_next(&dir, name, sizeof name, &is_dir)) {
        if (name[0] == '.' &&
            (text_equal(name, ".") || text_equal(name, ".."))) continue;
        if (!is_dir && !is_lua_file(name)) continue;

        uint32_t directory_length = text_length(s_picker_path);
        uint32_t name_length = text_length(name);
        if (directory_length + name_length + 2 > PATH_CAP) continue;

        char *entry_path = s_lua_entries[s_lua_entry_count];
        text_copy(entry_path, s_picker_path, PATH_CAP);
        if (directory_length > 1)
            entry_path[directory_length++] = '/';
        for (uint32_t i = 0; i < name_length; i++)
            entry_path[directory_length + i] = name[i];
        entry_path[directory_length + name_length] = 0;

        lv_obj_t *button = lv_button_create(s_picker_list);
        lv_obj_set_size(button, 214, 30);
        lv_obj_align(button, LV_ALIGN_TOP_LEFT, 2,
                     s_lua_entry_count * 33);
        lv_obj_add_event_cb(button, picker_entry_clicked, LV_EVENT_CLICKED,
                            entry_path);
        lv_obj_t *label = lv_label_create(button);
        char display_name[PART_CAP + 2];
        text_copy(display_name, name, sizeof display_name);
        if (is_dir) {
            uint32_t display_length = text_length(display_name);
            display_name[display_length] = '/';
            display_name[display_length + 1] = 0;
        }
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_width(label, 204);
        lv_label_set_text(label, display_name);
        lv_obj_center(label);
        s_lua_entry_count++;
    }
    hb_fs_dir_close(&dir);

    if (!s_lua_entry_count) {
        lv_obj_t *label = lv_label_create(s_picker_list);
        lv_label_set_text(label, "No Lua files or folders");
    }
}

static void result_back_clicked(lv_event_t *event)
{
    (void)event;
    if (s_running_lua_state) {
        lua_close(s_running_lua_state);
        s_running_lua_state = NULL;
        s_running_lua_thread = NULL;
        s_lua_waiting_input = false;
        lua_cleanup_temp_files();
        if (s_lua_memory_used != 0)
            output_line("Lua cleanup left allocated memory");
        lua_nano_fs_set_cwd(SHELL_ROOT);
    }
    lv_screen_load(s_picker_screen);
}

static void create_lua_file_picker(void)
{
    s_picker_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_picker_screen, lv_color_hex(0x071009), 0);
    lv_obj_set_style_bg_opa(s_picker_screen, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(s_picker_screen);
    lv_label_set_text(title, "Open Lua file");
    lv_obj_set_style_text_color(title, lv_color_hex(0xb7e8bd), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 7, 5);

    s_picker_path_label = lv_label_create(s_picker_screen);
    lv_label_set_long_mode(s_picker_path_label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_picker_path_label, 184);
    lv_obj_set_style_text_color(s_picker_path_label,
                                lv_color_hex(0xe4f6e5), 0);
    lv_obj_align(s_picker_path_label, LV_ALIGN_TOP_LEFT, 7, 29);

    lv_obj_t *parent = lv_button_create(s_picker_screen);
    lv_obj_set_size(parent, 42, 24);
    lv_obj_align(parent, LV_ALIGN_TOP_RIGHT, -7, 25);
    lv_obj_add_event_cb(parent, picker_parent_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *parent_label = lv_label_create(parent);
    lv_label_set_text(parent_label, "Up");
    lv_obj_center(parent_label);

    s_picker_list = lv_obj_create(s_picker_screen);
    lv_obj_set_size(s_picker_list, 230, 258);
    lv_obj_align(s_picker_list, LV_ALIGN_TOP_MID, 0, 57);
    lv_obj_set_style_bg_color(s_picker_list, lv_color_hex(0x020603), 0);
    lv_obj_set_style_border_color(s_picker_list, lv_color_hex(0x23472e), 0);
    lv_obj_set_style_pad_all(s_picker_list, 4, 0);
    lv_obj_set_scroll_dir(s_picker_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_picker_list, LV_SCROLLBAR_MODE_AUTO);

    s_result_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_result_screen, lv_color_hex(0x071009), 0);
    lv_obj_set_style_bg_opa(s_result_screen, LV_OPA_COVER, 0);

    s_result_title = lv_label_create(s_result_screen);
    lv_label_set_long_mode(s_result_title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_result_title, 172);
    lv_obj_set_style_text_color(s_result_title, lv_color_hex(0xb7e8bd), 0);
    lv_obj_align(s_result_title, LV_ALIGN_TOP_LEFT, 7, 7);

    lv_obj_t *back = lv_button_create(s_result_screen);
    lv_obj_set_size(back, 48, 25);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -7, 3);
    lv_obj_add_event_cb(back, result_back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, "Back");
    lv_obj_center(back_label);

    s_output_box = lv_obj_create(s_result_screen);
    lv_obj_set_size(s_output_box, 230, 277);
    lv_obj_align(s_output_box, LV_ALIGN_TOP_MID, 0, 37);
    lv_obj_set_style_bg_color(s_output_box, lv_color_hex(0x020603), 0);
    lv_obj_set_style_border_color(s_output_box, lv_color_hex(0x23472e), 0);
    lv_obj_set_style_border_width(s_output_box, 1, 0);
    lv_obj_set_style_pad_all(s_output_box, 5, 0);
    lv_obj_set_scroll_dir(s_output_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_output_box, LV_SCROLLBAR_MODE_AUTO);

    s_output_label = lv_label_create(s_output_box);
    lv_obj_set_width(s_output_label, 214);
    lv_label_set_long_mode(s_output_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(s_output_label, lv_color_hex(0xa6e6a8), 0);
    lv_obj_set_style_text_font(s_output_label, &lv_font_montserrat_14, 0);

    s_lua_input = lv_textarea_create(s_result_screen);
    lv_obj_set_size(s_lua_input, 230, 34);
    lv_obj_align(s_lua_input, LV_ALIGN_TOP_MID, 0, 208);
    lv_textarea_set_one_line(s_lua_input, true);
    lv_textarea_set_max_length(s_lua_input, LINE_CAP - 1);
    lv_textarea_set_placeholder_text(s_lua_input, "Script input");

    s_lua_keyboard = lv_keyboard_create(s_result_screen);
    lv_obj_set_size(s_lua_keyboard, 240, 185);
    lv_obj_align(s_lua_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(s_lua_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_textarea(s_lua_keyboard, s_lua_input);
    lv_obj_add_event_cb(s_lua_keyboard, lua_input_ready, LV_EVENT_READY, NULL);
    lua_set_input_visible(false);
}

HB_APP_ENTRY(payload_entry)
{
    hb_fs_mkdir("/Data");
    hb_fs_mkdir(SHELL_ROOT);
    create_lua_file_picker();
    picker_refresh();
    lv_screen_load(s_picker_screen);
    output_refresh();
}
