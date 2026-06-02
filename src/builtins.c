#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <unistd.h>
#include <pwd.h>
#include <dirent.h>
#include <signal.h>
#include <errno.h>

#include "builtins.h"
#include "io_helpers.h"


// ====== Command execution =====

/* Return: index of builtin or -1 if cmd doesn't match a builtin
 */
bn_ptr check_builtin(const char *cmd) {
    ssize_t cmd_num = 0;
    while (cmd_num < BUILTINS_COUNT &&
           strncmp(BUILTINS[cmd_num], cmd, MAX_STR_LEN) != 0) {
        cmd_num += 1;
    }
    return BUILTINS_FN[cmd_num];
}


// ===== Helpers =====

void print_shell_processes(void);

int is_d_flag(char *s) {
    if (s == NULL) {
        return 0;
    }
    return (strcmp(s, "--d") == 0);
}

int is_rec_flag(char *s) {
    if (s == NULL) {
        return 0;
    }
    return (strcmp(s, "--rec") == 0);
}

int is_f_flag(char *s) {
    if (s == NULL) {
        return 0;
    }
    return (strcmp(s, "--f") == 0);
}

int is_a_flag(char *s) {
    if (s == NULL) {
        return 0;
    }
    return (strcmp(s, "--a") == 0);
}

int parse_depth_value(char *text, long *output_depth) {
    if (text == NULL || text[0] == '\0' || output_depth == NULL) {
        return 0;
    }

    char *end = NULL;
    long value = strtol(text, &end, 10);
    if (end == text || *end != '\0') {
        return 0;
    }
    if (value < 0) {
        return 0;
    }
    *output_depth = value;
    return 1;
}

int component_is_all_dots(char *s, size_t len) {
    if (s == NULL || len == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        if (s[i] != '.') {
            return 0;
        }
    }
    return 1;
}

char *expand_dot_components_in_path(char *path) {
    if (path == NULL) {
        return NULL;
    }

    size_t n = strlen(path);
    size_t output_len = 0;
    size_t i = 0;

    int has_leading_slash = (n > 0 && path[0] == '/');
    if (has_leading_slash) {
        output_len += 1;
        i = 1;
    }

    while (i < n) {
        while (i < n && path[i] == '/') {
            i++;
        }
        if (i >= n) {
            break;
        }

        size_t part_start = i;
        while (i < n && path[i] != '/') {
            i++;
        }
        size_t part_len = i - part_start;

        if (part_len >= 3 && component_is_all_dots(path + part_start,
            part_len)) {
            size_t dots = part_len;
            size_t ups = dots - 1;
            output_len += (ups * 2) + (ups - 1);
            } else {
                output_len += part_len;
            }

        size_t j = i;
        while (j < n && path[j] == '/') {
            j++;
        }
        if (j < n) {
            output_len += 1;
        }
    }

    int has_trailing_slash = (n > 1 && path[n - 1] == '/');
    if (has_leading_slash && output_len > 0) {
        output_len += 1;
    }

    char *out = malloc(output_len + 1);
    if (out == NULL) return NULL;

    size_t out_i = 0;
    i = 0;

    if (has_leading_slash) {
        out[out_i++] = '/';
        i = 1;
    }

    while (i < n) {
        while (i < n && path[i] == '/') {
            i++;
        }
        if (i >= n) {
            break;
        }

        size_t part_start = i;
        while (i < n && path[i] != '/') {
            i++;
        }

        size_t part_len = i - part_start;
        if (out_i > 0 && out[out_i - 1] != '/') {
            out[out_i++] = '/';
        }
        if (part_len >= 3 && component_is_all_dots(path + part_start,
            part_len)) {
            size_t dots = part_len;
            size_t ups = dots - 1;

            for (size_t k = 0; k < ups; k++) {
                if (k > 0) {
                    out[out_i++] = '/';
                }
                out[out_i++] = '.';
                out[out_i++] = '.';
            }
        } else {
            memcpy(out + out_i, path + part_start, part_len);
            out_i += part_len;
        }
    }
    if (has_trailing_slash && out_i > 0 && out[out_i - 1] != '/') {
        out[out_i++] = '/';
    }

    out[out_i] = '\0';
    return out;
}

int contains_substring(char *name, char *sub) {
    if (name == NULL || sub == NULL) {
        return 0;
    }
    if (sub[0] == '\0') {
        return 1;
    }
    return strstr(name, sub) != NULL;
}

int is_hidden_name_default(char *name) {
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return 0;
    }
    return name[0] == '.';
}

int token_count(char **tokens) {
    int count = 0;
    while (tokens != NULL && tokens[count] != NULL) {
        count++;
    }
    return count;
}

char *get_home_directory(void) {
    struct passwd *user_entry = getpwuid(getuid());
    if (user_entry == NULL || user_entry->pw_dir == NULL ||
        user_entry->pw_dir[0] == '\0') {
        return NULL;
    }
    return user_entry->pw_dir;
}

int is_only_dots(char *s) {
    if (s == NULL || s[0] == '\0') {
        return 0;
    }
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] != '.') {
            return 0;
        }
    }
    return 1;
}

char *make_up_path(size_t num_dots) {
    size_t num_ups = num_dots - 1;
    size_t result_len = 3 * num_ups - 1;

    char *result = malloc(result_len + 1);
    if (result == NULL) {
        return NULL;
    }

    size_t position = 0;
    for (size_t i = 0; i < num_ups; i++) {
        result[position++] = '.';
        result[position++] = '.';
        if (i + 1 < num_ups) {
            result[position++] = '/';
        }
    }
    result[position] = '\0';
    return result;
}

int is_dot_or_dotdot(char *name) {
    if (name == NULL) return 0;
    return strcmp(name, ".") == 0 || strcmp(name, "..") == 0;
}

char *join_paths(char *base, char *name) {
    if (base == NULL || name == NULL) return NULL;

    size_t base_len = strlen(base);
    size_t name_len = strlen(name);
    int needs_slash = 1;
    if (base_len == 0) {
        needs_slash = 0;
    } else if (base[base_len - 1] == '/') {
        needs_slash = 0;
    }

    size_t total = base_len + (needs_slash ? 1 : 0) + name_len;
    char *full = malloc(total + 1);
    if (full == NULL) return NULL;

    size_t pos = 0;
    memcpy(full + pos, base, base_len);
    pos += base_len;
    if (needs_slash) {
        full[pos++] = '/';
    }

    memcpy(full + pos, name, name_len);
    pos += name_len;
    full[pos] = '\0';
    return full;
}

void ls_visit_dir(char *dir_path, int show_hidden, char *filter_text,
    int recursive, long depth_limit, long current_depth) {
    DIR *folder = opendir(dir_path);
    if (folder == NULL) return;

    while (1) {
        struct dirent *entry = readdir(folder);
        if (entry == NULL) break;

        char *name = entry->d_name;
        int hidden = 0;
        if (!show_hidden) {
            hidden = is_hidden_name_default(name);
        }

        int matches = 1;
        if (filter_text != NULL) {
            matches = contains_substring(name, filter_text);
        }
        if (!hidden && matches) {
            display_message(name);
            display_message("\n");
        }

        int can_go_deeper = recursive && (depth_limit < 0 ||
            current_depth < depth_limit);
        if (can_go_deeper && !hidden && !is_dot_or_dotdot(name)) {
            char *child_path = join_paths(dir_path, name);
            if (child_path != NULL) {
                DIR *child_folder = opendir(child_path);
                if (child_folder != NULL) {
                    closedir(child_folder);
                    ls_visit_dir(child_path, show_hidden,
                        filter_text, recursive, depth_limit,
                        current_depth + 1);
                }
                free(child_path);
            }
        }
    }

    closedir(folder);
}

int open_input_source(char **token_arr, FILE **input_file,
    int *should_close) {
    *input_file = NULL;
    *should_close = 0;

    if (token_arr[1] != NULL) {
        *input_file = fopen(token_arr[1], "r");
        if (*input_file == NULL) {
            display_error("ERROR: Cannot open file", "");
            return -1;
        }
        *should_close = 1;
        return 0;
    }
    *input_file = stdin;
    return 0;
}

ssize_t cat_from_stream(FILE *input_file) {
    char buffer[1024];

    if (input_file == stdin) {
        while (1) {
            ssize_t bytes_read = read(STDIN_FILENO, buffer,
                sizeof(buffer));

            if (bytes_read > 0) {
                ssize_t total_written = 0;

                while (total_written < bytes_read) {
                    ssize_t bytes_written = write(STDOUT_FILENO,
                        buffer + total_written, bytes_read -
                        total_written);

                    if (bytes_written < 0) {
                        if (errno == EINTR) {
                            continue;
                        }
                        display_error("ERROR: Cannot open file", "");
                        return -1;
                    }
                    total_written += bytes_written;
                }
            } else if (bytes_read == 0) {
                return 0;
            } else {
                if (errno == EINTR) {
                    display_message("\n");
                    fflush(stdout);
                    return 0;
                }
                display_error("ERROR: Cannot open file", "");
                return -1;
            }
        }
    }

    size_t bytes_read = 0;
    while ((bytes_read = fread(buffer, 1, sizeof(buffer), input_file))
        > 0) {
        size_t bytes_written = fwrite(buffer, 1, bytes_read, stdout);
        if (bytes_written < bytes_read) {
            display_error("ERROR: Cannot open file", "");
            return -1;
        }
    }

    if (ferror(input_file)) {
        if (errno == EINTR) {
            clearerr(input_file);
            display_message("\n");
            fflush(stdout);
            return 0;
        }
        display_error("ERROR: Cannot open file", "");
        return -1;
    }
    return 0;
}

ssize_t wc_from_stream(FILE *input_file) {
    char buffer[1024];
    int in_word = 0;
    size_t word_count = 0;
    size_t char_count = 0;
    size_t newline_count = 0;

    if (input_file == stdin) {
        while (1) {
            ssize_t bytes_read = read(STDIN_FILENO, buffer,
                sizeof(buffer));

            if (bytes_read > 0) {
                char_count += (size_t) bytes_read;

                for (ssize_t i = 0; i < bytes_read; i++) {
                    if (buffer[i] == '\n') {
                        newline_count++;
                    }

                    if (isspace((unsigned char) buffer[i])) {
                        in_word = 0;
                    } else if (!in_word) {
                        word_count++;
                        in_word = 1;
                    }
                }

            } else if (bytes_read == 0) {
                break;
            } else {
                if (errno == EINTR) {
                    display_message("\n");
                    fflush(stdout);
                    return 0;
                }
                display_error("ERROR: Cannot open file", "");
                return -1;
            }
        }
    } else {
        size_t bytes_read = 0;
        while ((bytes_read = fread(buffer, 1, sizeof(buffer), input_file))
            > 0) {
            char_count += bytes_read;

            for (size_t i = 0; i < bytes_read; i++) {
                if (buffer[i] == '\n') {
                    newline_count++;
                }
                if (isspace((unsigned char)buffer[i])) {
                    in_word = 0;
                } else if (!in_word) {
                    word_count++;
                    in_word = 1;
                }
            }
        }
        if (ferror(input_file)) {
            if (errno == EINTR) {
                clearerr(input_file);
                display_message("\n");
                fflush(stdout);
                return 0;
            }
            display_error("ERROR: Cannot open file", "");
            return -1;
        }
    }

    char output_line[128];
    snprintf(output_line, sizeof(output_line),
        "word count %zu\n", word_count);
    display_message(output_line);

    snprintf(output_line, sizeof(output_line),
        "character count %zu\n", char_count);
    display_message(output_line);

    snprintf(output_line, sizeof(output_line),
        "newline count %zu\n", newline_count);
    display_message(output_line);

    fflush(stdout);
    return 0;
}

int parse_positive_number(char *text, long *value) {
    if (text == NULL || value == NULL) { return -1; }

    char *end_ptr = NULL;
    long parsed_value = strtol(text, &end_ptr, 10);
    if (*text == '\0' || *end_ptr != '\0') {
        return -1;
    }
    if (parsed_value <= 0) { return -1; }

    *value = parsed_value;
    return 0;
}

// ===== Builtins =====


ssize_t bn_ls(char **tokens) {
    int argc = token_count(tokens);

    int show_hidden = 0;
    char *filter_text = NULL;

    int recursive = 0;
    int depth_set = 0;
    long depth_value = 0;

    char *path = ".";
    int path_seen = 0;

    for (int i = 1; i < argc; i++) {
        if (is_a_flag(tokens[i])) {
            show_hidden = 1;

        } else if (is_f_flag(tokens[i])) {
            if (i + 1 >= argc || tokens[i + 1] == NULL ||
                tokens[i + 1][0] == '\0') {
                display_error("ERROR: Builtin failed: ", "ls");
                return 0;
            }
            filter_text = tokens[i + 1];
            i++;

        } else if (is_rec_flag(tokens[i])) {
            recursive = 1;

        } else if (is_d_flag(tokens[i])) {
            if (i + 1 >= argc || tokens[i + 1] == NULL ||
                tokens[i + 1][0] == '\0') {
                display_error("ERROR: Builtin failed: ", "ls");
                return 0;
            }
            if (!parse_depth_value(tokens[i + 1], &depth_value)) {
                display_error("ERROR: Builtin failed: ", "ls");
                return 0;
            }
            depth_set = 1;
            i++;

        } else {
            if (tokens[i] != NULL &&
                strncmp(tokens[i], "--", 2) == 0) {
                display_error("ERROR: Builtin failed: ", "ls");
                return 0;
            }
            if (tokens[i] == NULL || tokens[i][0] == '\0') {
                display_error("ERROR: Invalid path", "");
                return 0;
            }
            if (path_seen) {
                display_error(
                    "ERROR: Too many arguments: ls takes a single path"
                    , "");
                return 0;
            }
            path = tokens[i];
            path_seen = 1;
        }
    }

    if (depth_set && !recursive) {
        display_error("ERROR: Builtin failed: ", "ls");
        return 0;
    }

    long depth_limit = 0;
    if (recursive) {
        if (depth_set) {
            depth_limit = depth_value;
        } else {
            depth_limit = -1;
        }
    } else {
        depth_limit = 0;
    }

    char *expanded_path = expand_dot_components_in_path(path);
    if (expanded_path == NULL) {
        display_error("ERROR: Builtin failed: ", "ls");
        return 0;
    }

    DIR *folder = opendir(expanded_path);
    if (folder == NULL) {
        display_error("ERROR: Invalid path", "");
        free(expanded_path);
        return 0;
    }
    closedir(folder);

    if (recursive) {
        ls_visit_dir(expanded_path, show_hidden, filter_text, 1,
            depth_limit, 0);
    } else {
        ls_visit_dir(expanded_path, show_hidden, filter_text,
            0, 0, 0);
    }

    free(expanded_path);
    fflush(stdout);
    return 0;
}

ssize_t bn_wc(char **tokens) {
    FILE *input_file = NULL;
    int should_close = 0;

    if (open_input_source(tokens, &input_file, &should_close) != 0) {
        return 0;
    }

    ssize_t result = wc_from_stream(input_file);
    if (should_close) { fclose(input_file); }
    if (result != 0) { return 0; }

    return 0;
}

ssize_t bn_cat(char **tokens) {
    FILE *input_file = NULL;
    int should_close = 0;;

    if (open_input_source(tokens, &input_file, &should_close) != 0) {
        return 0;
    }

    ssize_t result = cat_from_stream(input_file);
    if (should_close) { fclose(input_file); }
    if (result != 0) { return 0; }

    return 0;
}

ssize_t bn_pwd(char **tokens) {
    (void)tokens;

    char current_dir[4096];
    if (getcwd(current_dir, sizeof(current_dir)) == NULL) {
        display_error("ERROR: Builtin failed", "pwd");
        return -1;
    }
    display_message(current_dir);
    display_message("\n");
    return 0;
}

ssize_t bn_cd(char **tokens) {
    int argc = token_count(tokens);
    if (argc > 2) {
        display_error("ERROR: Invalid path", "");
        return 0;
    }

    if (argc == 1) {
        char *home = get_home_directory();
        if (home == NULL || chdir(home) != 0) {
            display_error("ERROR: Invalid path", "");
        }
        return 0;
    }

    if (tokens[1] == NULL || tokens[1][0] == '\0') {
        display_error("ERROR: Invalid path", "");
        return 0;
    }

    if (is_only_dots(tokens[1])) {
        size_t num_dots = strlen(tokens[1]);

        if (num_dots == 1) {
            return 0;
        }
        if (num_dots == 2) {
            if (chdir("..") != 0) {
                display_error("ERROR: Invalid path", "");
            }
            return 0;
        }

        char *up_path = make_up_path(num_dots);
        if (up_path == NULL) {
            display_error("ERROR: Invalid path", "");
            return 0;
        }
        if (chdir(up_path) != 0) {
            display_error("ERROR: Invalid path", "");
        }
        free(up_path);
        return 0;
    }

    if (chdir(tokens[1]) != 0) {
        display_error("ERROR: Invalid path", "");
    }
    return 0;
}

/* Prereq: tokens is a NULL terminated sequence of strings.
 * Return 0 on success and -1 on error ... but there are no errors on echo. 
 */
ssize_t bn_echo(char **tokens) {
    int printed_any = 0;
    for (size_t i = 1; tokens[i] != NULL; i++) {
        if (tokens[i][0] == '\0') {
            continue;
        }
        if (printed_any) {
            display_message(" ");
        }
        display_message(tokens[i]);
        printed_any = 1;
    }
    display_message("\n");

    return 0;
}

ssize_t bn_kill(char **tokens) {
    if (tokens == NULL) { return -1; }
    if (tokens[1] == NULL || tokens[3] != NULL) { return -1; }

    long pid_value = 0;
    if (parse_positive_number(tokens[1], &pid_value) != 0) {
        display_error("ERROR: The process does not exist", "");
        return 0;
    }

    int signal_number = SIGTERM;
    if (tokens[2] != NULL) {
        long parsed_signal = 0;

        if (parse_positive_number(tokens[2], &parsed_signal) != 0) {
            display_error("ERROR: Invalid signal specified", "");
            return 0;
        }

        if (parsed_signal >= NSIG) {
            display_error("ERROR: Invalid signal specified", "");
            return 0;
        }
        signal_number = (int) parsed_signal;
    }

    if (kill((pid_t) pid_value, signal_number) != 0) {
        if (errno == ESRCH) {
            display_error("ERROR: The process does not exist", "");
            return 0;
        }
        if (errno == EINVAL) {
            display_error("ERROR: Invalid signal specified", "");
            return 0;
        }
        return -1;
    }

    return 0;
}

ssize_t bn_ps(char **tokens) {
    if (tokens == NULL) { return -1; }
    if (tokens[1] != NULL) { return -1; }
    print_shell_processes();
    return 0;
}
