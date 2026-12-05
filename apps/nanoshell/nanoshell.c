#include "hb_sdk.h"
#include "lvgl/lvgl.h"

#define SHELL_ROOT       "/Data/NanoShell"
#define PATH_CAP         256
#define PART_CAP         64
#define MAX_PARTS        24
#define LINE_CAP         128
#define TOKEN_CAP        128
#define MAX_TOKENS       24
#define OUTPUT_CAP       4096
#define FILE_CAP         2048
#define HISTORY_CAP      12
#define DIR_ENTRY_CAP    64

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

static token_t s_tokens[MAX_TOKENS];
static token_t s_test_tokens[MAX_TOKENS];
static char s_output[OUTPUT_CAP];
static char s_file[FILE_CAP];
static char s_clean[FILE_CAP];
static char s_cwd[PATH_CAP] = "/";
static char s_history[HISTORY_CAP][LINE_CAP];
static char s_parts[MAX_PARTS][PART_CAP];
static char s_input_copy[LINE_CAP];
static char s_prompt_text[PATH_CAP + 3];
static int s_token_count;
static int s_history_count;
static int s_history_pos;

static lv_obj_t *s_output_box;
static lv_obj_t *s_output_label;
static lv_obj_t *s_prompt;
static lv_obj_t *s_input;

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

static bool tokenize(const char *line)
{
    s_token_count = 0;
    return tokenize_into(line, s_tokens, &s_token_count);
}

static bool token_is_word(const token_t *token, const char *text)
{
    return token->kind == TOKEN_WORD && text_equal(token->text, text);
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
        output_line("file too large (2047 byte limit)");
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
    output_line("NanoShell: a NanoOS app, not Linux/BusyBox.");
    output_line("Files are confined to /Data/NanoShell (shown as /).");
    output_line("help clear echo pwd cd ls cat head tail");
    output_line("mkdir touch rm rmdir cp mv history uname uptime selftest exit");
    output_line("Quotes and ; work. echo supports > and >>.");
    output_line("No pipes, scripts, variables, globbing, or external programs.");
    output_line("rm only removes one file; rmdir only removes empty dirs.");
    output_line("cp/mv refuse to overwrite existing files.");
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

    if (!resolve_path("/.nanoshell-cp-source", source_path, source_display) ||
        !resolve_path("/.nanoshell-cp-target", target_dir, target_display) ||
        !resolve_path("/.nanoshell-cp-target/.nanoshell-cp-source",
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

    ok = test_path("../../outside", "/Data/NanoShell/outside") &&
         test_path("/Data/NanoShell/docs/../file", "/Data/NanoShell/file");
    if (ok) passed++; else failed++;

    char test_path_name[PATH_CAP];
    char display[PATH_CAP];
    ok = resolve_path("/.nanoshell-selftest", test_path_name, display) &&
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

static bool parse_line(const char *line)
{
    if (!tokenize(line)) {
        output_line("syntax error or command too long");
        return false;
    }
    int start = 0;
    for (int i = 0; i <= s_token_count; i++) {
        if (i == s_token_count || s_tokens[i].kind == TOKEN_SEMICOLON) {
            if (i > start) {
                int count = i - start;
                token_t *tokens = &s_tokens[start];
                int redirect_at = -1;
                token_kind_t redirect_kind = TOKEN_WORD;
                bool unsupported = false;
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
                } else if (redirect_at >= 0) {
                    if (!token_is_word(&tokens[0], "echo") ||
                        redirect_at + 2 != count ||
                        tokens[redirect_at + 1].kind != TOKEN_WORD) {
                        output_line("only echo supports > or >>");
                    } else {
                        command_echo(redirect_at, tokens, redirect_kind,
                                    tokens[redirect_at + 1].text);
                    }
                } else if (tokens[0].kind != TOKEN_WORD) {
                    output_line("syntax error");
                } else {
                    int argc = count;
                    const char *cmd = tokens[0].text;
                    if (text_equal(cmd, "help")) command_help();
                    else if (text_equal(cmd, "clear")) s_output[0] = 0;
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
                        if (argc != 1) output_line("usage: uname");
                        else output_line("NanoOS (not Linux)");
                    } else if (text_equal(cmd, "uptime")) {
                        if (argc != 1) output_line("usage: uptime");
                        else {
                            output_text("up ");
                            output_number(hb_time_uptime_ms() / 1000);
                            output_line(" seconds");
                        }
                    } else if (text_equal(cmd, "selftest")) {
                        if (argc != 1) output_line("usage: selftest");
                        else command_selftest();
                    } else if (text_equal(cmd, "exit")) {
                        output_line("Tap Home to close NanoShell.");
                    } else {
                        output_text("command not found: ");
                        output_line(cmd);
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

HB_APP_ENTRY(payload_entry)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x071009), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "NanoShell - NanoOS app");
    lv_obj_set_style_text_color(title, lv_color_hex(0xb7e8bd), 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 7, 4);

    s_output_box = lv_obj_create(screen);
    lv_obj_set_size(s_output_box, 234, 172);
    lv_obj_align(s_output_box, LV_ALIGN_TOP_MID, 0, 27);
    lv_obj_set_style_bg_color(s_output_box, lv_color_hex(0x020603), 0);
    lv_obj_set_style_border_color(s_output_box, lv_color_hex(0x23472e), 0);
    lv_obj_set_style_border_width(s_output_box, 1, 0);
    lv_obj_set_style_pad_all(s_output_box, 5, 0);
    lv_obj_set_scroll_dir(s_output_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_output_box, LV_SCROLLBAR_MODE_AUTO);

    s_output_label = lv_label_create(s_output_box);
    lv_obj_set_width(s_output_label, 220);
    lv_label_set_long_mode(s_output_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(s_output_label, lv_color_hex(0xa6e6a8), 0);
    lv_obj_set_style_text_font(s_output_label, &lv_font_montserrat_14, 0);

    s_prompt = lv_label_create(screen);
    lv_label_set_long_mode(s_prompt, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_prompt, 145);
    lv_obj_set_style_text_color(s_prompt, lv_color_hex(0xe4f6e5), 0);
    lv_obj_align(s_prompt, LV_ALIGN_TOP_LEFT, 8, 207);
    update_prompt();

    make_button(screen, "UP", 166, history_up);
    make_button(screen, "DN", 200, history_down);

    s_input = lv_textarea_create(screen);
    lv_obj_set_size(s_input, 234, 36);
    lv_obj_align(s_input, LV_ALIGN_TOP_MID, 0, 230);
    lv_textarea_set_one_line(s_input, true);
    lv_textarea_set_max_length(s_input, LINE_CAP - 1);
    lv_textarea_set_placeholder_text(s_input, "type a command");
    lv_obj_set_style_bg_color(s_input, lv_color_hex(0x101c12), 0);
    lv_obj_set_style_text_color(s_input, lv_color_hex(0xf0fff1), 0);
    lv_obj_set_style_border_color(s_input, lv_color_hex(0x47744e), 0);

    lv_obj_t *keyboard = lv_keyboard_create(screen);
    lv_obj_set_size(keyboard, 240, 164);
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_textarea(keyboard, s_input);
    lv_obj_add_event_cb(keyboard, command_ready, LV_EVENT_READY, NULL);

    hb_fs_mkdir("/Data");
    hb_fs_mkdir(SHELL_ROOT);
    output_line("NanoShell: a small NanoOS command app.");
    output_line("This is not Linux or BusyBox. Type help.");
    output_line("Sandbox: / maps to /Data/NanoShell.");
    output_refresh();
}
