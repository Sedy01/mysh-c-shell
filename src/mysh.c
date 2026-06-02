#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <unistd.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>

#include "builtins.h"
#include "io_helpers.h"
#include "variables.h"
#include "commands.h"
#include "socket.h"

#define MAX_TOKEN_LEN 128


typedef struct ServerClient{
    int sock_fd;
    char buf[BUF_SIZE];
    int inbuf;
    int client_id;
    struct ServerClient *next;
} ServerClient;

sig_atomic_t sigint_received = 0;
sig_atomic_t background_child_finished = 0;

typedef struct {
    int job_number;
    pid_t display_pid;
    pid_t *pids;
    size_t num_pids;
    size_t remaining_pids;
    char *command_line;
} BackgroundJob;

typedef struct {
    BackgroundJob *jobs;
    size_t len;
    size_t size;
    int next_job_number;
} BackgroundJobList;

BackgroundJobList background_job_list;

int hostname_is_local(char *hostname) {
    return strcmp(hostname, "127.0.0.1") == 0 ||
        strcmp(hostname, "localhost") == 0;
}

int try_setup_server_socket(struct listen_sock *s, int port_number) {
    s->addr = malloc(sizeof(struct sockaddr_in));
    if (s->addr == NULL) { return -1; }

    s->addr->sin_family = AF_INET;
    s->addr->sin_port = htons(port_number);
    memset(&(s->addr->sin_zero), 0, 8);
    s->addr->sin_addr.s_addr = INADDR_ANY;
    s->sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (s->sock_fd < 0) {
        free(s->addr);
        s->addr = NULL;
        return -1;
    }

    int on = 1;
    if (setsockopt(s->sock_fd, SOL_SOCKET, SO_REUSEADDR,
        (char *)&on, sizeof(on)) < 0) {
        close(s->sock_fd);
        free(s->addr);
        s->addr = NULL;
        s->sock_fd = -1;
        return -1;
    }

    if (bind(s->sock_fd, (struct sockaddr *)s->addr,
        sizeof(*(s->addr))) < 0) {
        close(s->sock_fd);
        free(s->addr);
        s->addr = NULL;
        s->sock_fd = -1;
        return -1;
    }

    if (listen(s->sock_fd, MAX_BACKLOG) < 0) {
        close(s->sock_fd);
        free(s->addr);
        s->addr = NULL;
        s->sock_fd = -1;
        return -1;
    }
    return 0;
}

void close_server_clients(ServerClient *clients) {
    ServerClient *curr = clients;
    while (curr != NULL) {
        ServerClient *next = curr->next;
        close(curr->sock_fd);
        free(curr);
        curr = next;
    }
}

void close_server_socket(struct listen_sock *server, int *server_running,
    ServerClient **clients) {
    if (*server_running == 0) { return; }
    close_server_clients(*clients);
    *clients = NULL;
    close(server->sock_fd);
    free(server->addr);
    server->addr = NULL;
    server->sock_fd = -1;
    *server_running = 0;
}

int accept_server_client(struct listen_sock *server, ServerClient **clients,
    int *next_client_id) {
    struct sockaddr_in peer;
    socklen_t peer_len = sizeof(peer);
    int client_fd = accept(server->sock_fd, (struct sockaddr *)&peer,
        &peer_len);
    if (client_fd < 0) { return -1; }

    ServerClient *new_client = malloc(sizeof(ServerClient));
    if (new_client == NULL ) {
        close(client_fd);
        return -1;
    }

    new_client->sock_fd = client_fd;
    new_client->inbuf = 0;
    new_client->client_id = *next_client_id;
    (*next_client_id)++;
    memset(new_client->buf, 0, BUF_SIZE);
    new_client->next = NULL;
    if (*clients == NULL) { *clients = new_client; }
    else {
        ServerClient *curr = *clients;
        while (curr->next != NULL) {
            curr = curr->next;
        }
        curr->next = new_client;
    }

    return 0;
}

ServerClient *find_server_client(ServerClient *clients, int sock_fd) {
    ServerClient *curr = clients;
    while (curr != NULL) {
        if (curr->sock_fd == sock_fd) {
            return curr;
        }
        curr = curr->next;
    }
    return NULL;
}

void remove_server_client(ServerClient **clients, ServerClient *target) {
    ServerClient *curr = *clients;
    ServerClient *prev = NULL;
    while (curr != NULL) {
        if (curr == target) {
            if (prev == NULL) {
                *clients = curr->next;
            } else {
                prev->next = curr->next;
            }
            close(curr->sock_fd);
            free(curr);
            return;
        }
        prev = curr;
        curr = curr->next;
    }
}

void display_server_message(char *message, int *prompt_displayed,
    int shell_input) {
    if (shell_input && *prompt_displayed) { display_message("\n"); }
    display_message(message);
    display_message("\n");
    fflush(stdout);
}

void brodcast_server_message(ServerClient **clients, char *message) {
    char network_buf[BUF_SIZE];
    size_t message_len = strlen(message);
    if (message_len + 2 >= BUF_SIZE) { return; }

    memcpy(network_buf, message, message_len);
    network_buf[message_len] = '\r';
    network_buf[message_len + 1] = '\n';
    network_buf[message_len + 2] = '\0';

    ServerClient *curr = *clients;
    while (curr != NULL) {
        ServerClient *next = curr->next;
        int write_result = write_to_socket(curr->sock_fd, network_buf,
            message_len + 2);

        if (write_result == 2) { remove_server_client(clients, curr); }
        curr = next;
    }
}

int count_connected_clients(ServerClient *clients) {
    int count = 0;
    ServerClient *curr = clients;
    while (curr != NULL) {
        count ++;
        curr = curr->next;
    }
    return count;
}

void send_local_server_message(ServerClient **clients, int *next_client_id,
    char *message, int *prompt_displayed, int shell_input) {
    char formatted_message[BUF_SIZE];
    int client_id = *next_client_id;
    (*next_client_id)++;
    snprintf(formatted_message, sizeof(formatted_message),
        "client%d: %s", client_id, message);
    display_server_message(formatted_message, prompt_displayed,
        shell_input);
    brodcast_server_message(clients, formatted_message);
}

int write_message_to_socket(int sock_fd, char *message) {
    char network_buf[BUF_SIZE];
    size_t message_len = strlen(message);
    if (message_len + 2 >= BUF_SIZE) {
        return -1;
    }

    memcpy(network_buf, message, message_len);
    network_buf[message_len] = '\r';
    network_buf[message_len + 1] = '\n';
    network_buf[message_len + 2] = '\0';

    if (write_to_socket(sock_fd, network_buf, message_len + 2) != 0) {
        return -1;
    }
    return 0;
}

void handle_server_client_input(ServerClient **clients,
    ServerClient *client, int *prompt_displayed, int shell_input) {
    int read_result = read_from_socket(client->sock_fd, client->buf,
        &(client->inbuf));
    if (read_result == -1 || read_result == 1) {
        remove_server_client(clients, client);
        return;
    }

    char *message = NULL;
    while (get_message(&message, client->buf, &(client->inbuf)) == 0) {
        if (strcmp(message, "\\connected") == 0) {
            char count_message[32];
            snprintf(count_message, sizeof(count_message),
                "%d", count_connected_clients(*clients));

            if (write_message_to_socket(client->sock_fd,
                count_message) != 0) {
                free(message);
                remove_server_client(clients, client);
                return;
            }
            free(message);
            continue;
        }

        char formatted_message[BUF_SIZE];
        snprintf(formatted_message, BUF_SIZE, "client%d: %s",
            client->client_id, message);
        display_server_message(formatted_message, prompt_displayed,
            shell_input);
        brodcast_server_message(clients, formatted_message);
        free(message);
    }
}

int connect_to_host(char *port_str, char *hostname) {
    struct hostent *server_host = gethostbyname(hostname);
    if (server_host == NULL) { return -1; }

    int sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_fd < 0) { return -1; }

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(atoi(port_str));
    memcpy(&server_addr.sin_addr, server_host->h_addr_list[0],
        server_host->h_length);

    if (connect(sock_fd, (struct sockaddr *)&server_addr,
        sizeof(server_addr)) < 0) {
        close(sock_fd);
        return -1;
    }
    return sock_fd;
}

int send_one_message(char *port_str, char *hostname, char *message) {
    int sock_fd = connect_to_host(port_str, hostname);
    if (sock_fd < 0) { return -1; }

    if (write_message_to_socket(sock_fd, message) != 0) {
        close(sock_fd);
        return -1;
    }

    char socket_buf[BUF_SIZE];
    int inbuf = 0;
    memset(socket_buf, 0, BUF_SIZE);

    while (1) {
        int read_result = read_from_socket(sock_fd, socket_buf, &inbuf);
        if (read_result == -1 || read_result == 1) { break; }

        if (read_result == 0) {
            char *reply = NULL;
            if (get_message(&reply, socket_buf, &inbuf) == 0) {
                free(reply);
            }
            break;
        }
    }
    close(sock_fd);
    return 0;
}

char *join_send_message(char **tokens, int start_index) {
    size_t total_len = 0;
    int count = 0;
    for (int i = start_index; tokens[i] != NULL; i++) {
        total_len += strlen(tokens[i]);
        count++;
    }
    if (count == 0) { return NULL; }

    total_len += (count - 1) + 1;
    char *message = malloc(total_len);
    if (message == NULL) { return NULL; }

    message[0] = '\0';
    for (int i = start_index; tokens[i] != NULL; i++) {
        strcat(message, tokens[i]);
        if (tokens[i + 1] != NULL) {
            strcat(message, " ");
        }
    }
    return message;
}

void init_background_job_list(BackgroundJobList *job_list) {
    job_list->jobs = NULL;
    job_list->len = 0;
    job_list->size = 0;
    job_list->next_job_number = 1;
}

void free_background_job(BackgroundJob *job) {
    if (job == NULL) { return; }
    free(job->pids);
    free(job->command_line);
    job->pids = NULL;
    job->command_line = NULL;
    job->num_pids = 0;
    job->remaining_pids = 0;
    job->display_pid = 0;
    job->job_number = 0;
}

void free_background_job_list(BackgroundJobList *job_list) {
    if (job_list == NULL ) { return; }

    for (size_t i = 0; i < job_list->len; i++) {
        free_background_job(&job_list->jobs[i]);
    }

    free(job_list->jobs);
    job_list->jobs = NULL;
    job_list->len = 0;
    job_list->size = 0;
    job_list->next_job_number = 1;
}

int ensure_background_job_space(BackgroundJobList *job_list) {
    if (job_list->len < job_list->size) { return 0; }

    size_t new_size = 4;
    if (job_list->size > 0) {
        new_size = job_list->size * 2;
    }

    BackgroundJob *new_jobs = realloc(job_list->jobs,
        sizeof(BackgroundJob) * new_size);
    if (new_jobs == NULL) { return -1; }

    job_list->jobs = new_jobs;
    job_list->size = new_size;
    return 0;
}

char *copy_background_command(char *input_line) {
    size_t len = strlen(input_line);
    while (len > 0 && isspace((unsigned char) input_line[len - 1])) {
        len--;
    }
    if (len > 0 && input_line[len - 1] == '&') { len--; }

    while (len > 0 && isspace((unsigned char) input_line[len - 1])) {
        len--;
    }

    size_t start = 0;
    while (start < len && isspace((unsigned char) input_line[start])) {
        start++;
    }

    size_t command_len = len - start;
    char *copy = malloc(command_len + 1);
    if (copy == NULL) { return NULL; }

    memcpy(copy, input_line + start, command_len);
    copy[command_len] = '\0';
    return copy;
}

void print_background_start(BackgroundJob *job) {
    char message[128];
    snprintf(message, sizeof(message), "[%d] %d\n",
        job->job_number, job->display_pid);
    display_message(message);
    fflush(stdout);
}

void print_background_done(BackgroundJob *job) {
    char message[1024];
    snprintf(message, sizeof(message), "[%d]+ Done %s\n",
        job->job_number, job->command_line);
    display_message(message);
    fflush(stdout);
}

int add_background_job(BackgroundJobList *job_list, pid_t *pids,
    size_t num_pids, pid_t display_pid, char *command_line) {
    if (ensure_background_job_space(job_list) != 0) {
        return -1;
    }

    if (job_list->len == 0) { job_list->next_job_number = 1; }

    BackgroundJob *job = &job_list->jobs[job_list->len];
    job->job_number = job_list->next_job_number;
    job_list->next_job_number++;

    job->display_pid = display_pid;
    job->pids = pids;
    job->num_pids = num_pids;
    job->remaining_pids = num_pids;
    job->command_line = command_line;

    job_list->len++;
    print_background_start(job);
    return 0;
}

void remove_background_job_at(BackgroundJobList *job_list, size_t index) {
    free_background_job(&job_list->jobs[index]);

    for (size_t i = index; i + 1 < job_list->len; i++) {
        job_list->jobs[i] = job_list->jobs[i + 1];
    }
    job_list->len--;

    if (job_list->len == 0) { job_list->next_job_number = 1; }
}

void reap_finished_background_jobs(BackgroundJobList *job_list) {
    int status = 0;
    pid_t finished_pid = 0;

    while ((finished_pid = waitpid(-1, &status, WNOHANG)) > 0) {
        int found = 0;
        for (size_t i = 0; i < job_list->len && !found; i++) {
            BackgroundJob *job = &job_list->jobs[i];

            for (size_t j = 0; j < job->num_pids; j++) {
                if (job->pids[j] == finished_pid) {
                    job->pids[j] = -1;

                    if (job->remaining_pids > 0) {
                        job->remaining_pids--;
                    }
                    if (job->remaining_pids == 0) {
                        print_background_done(job);
                        remove_background_job_at(job_list, i);
                    }
                    found = 1;
                    break;
                }
            }
        }
    }
}

void redirect_background_stdin(void) {
    int dev_null_fd = open("/dev/null", O_RDONLY);
    if (dev_null_fd < 0) { _exit(1); }
    if (dup2(dev_null_fd, STDIN_FILENO) < 0) {
        close(dev_null_fd);
        _exit(1);
    }
    close(dev_null_fd);
}

void truncate_token(char *s) {
    if (s == NULL) return;

    size_t i = 0;
    while (s[i] != '\0' && i <= MAX_TOKEN_LEN) {
        i++;
    }
    if (i > MAX_TOKEN_LEN) {
        s[MAX_TOKEN_LEN] = '\0';
    }

}

int check_output_size(char **output, size_t *output_size, size_t needed_size) {
    if (*output_size >= needed_size) return 0;
    size_t new_size = *output_size;
    if (*output_size == 0) {
        new_size = 64;
    }

    while (new_size < needed_size) {
        new_size *= 2;
    }
    char *new_output = realloc(*output, new_size);
    if (new_output == NULL) return -1;
    *output = new_output;
    *output_size = new_size;

    return 0;
}

int append_char_to_output(char **output, size_t *output_len,
    size_t *output_size, char c) {
    if (check_output_size(output, output_size, *output_len + 2)
        != 0) {
        return -1;
    }
    (*output)[*output_len] = c;
    (*output_len)++;
    (*output)[*output_len] = '\0';

    return 0;
}

int append_string_to_output(char **output, size_t *output_len,
    size_t *output_size, char *s) {
    if (s == NULL) s = "";

    size_t s_len = strlen(s);
    if (check_output_size(output, output_size, *output_len + s_len
        + 1) != 0) {
        return -1;
    }

    memcpy(*output + *output_len, s, s_len);
    *output_len += s_len;
    (*output)[*output_len] = '\0';
    return 0;
}

char *expand_token(VariableTable *table, char *token) {
    char *output = NULL;
    size_t output_len = 0;
    size_t output_size = 0;

    if (append_char_to_output(&output, &output_len, &output_size, '\0') != 0) {
        free(output);
        return NULL;
    }
    output_len = 0;

    for (size_t i = 0; token[i] != '\0'; ) {
        if (token[i] != '$') {
            if (append_char_to_output(&output, &output_len, &output_size,
                token[i]) != 0) {
                free(output);
                return NULL;
            }
            i++;
            continue;
        }
        if (token[i + 1] == '\0') {
            i++;
            continue;
        }
        char next = token[i + 1];
        if (!(isalpha(next) || next == '_')) {
            if (append_char_to_output(&output, &output_len, &output_size,
                '$') != 0) {
                free(output);
                return NULL;
            }
            i++;
            continue;
        }

        size_t name_start = i + 1;
        size_t j = name_start + 1;
        while (token[j] != '\0' && token[j] != '$' && (isalnum(token[j])
            || token[j] == '_')) {
            j++;
        }

        size_t name_len = j - name_start;
        char *name = malloc(name_len + 1);
        if (name == NULL) {
            free(output);
            return NULL;
        }
        memcpy(name, token + name_start, name_len);
        name[name_len] = '\0';

        char *value = get_variable(table, name);
        if (append_string_to_output(&output, &output_len, &output_size, value)
            != 0) {
            free(name);
            free(output);
            return NULL;
        }
        free(name);
        i = j;
    }

    return output;
}

int run_client_session(char *port_str, char *hostname, VariableTable *table) {
    int sock_fd = connect_to_host(port_str, hostname);
    if (sock_fd < 0) { return -1; }

    char socket_buf[BUF_SIZE];
    int inbuf = 0;
    memset(socket_buf, 0, BUF_SIZE);
    char input_buf[MAX_STR_LEN + 1];
    char queued_buf[MAX_STR_LEN + 1];
    int has_queued = 0;
    queued_buf[0] = '\0';

    while (1) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(sock_fd, &read_fds);
        int max_fd = sock_fd;

        if (!has_queued) {
            FD_SET(STDIN_FILENO, &read_fds);
            if (STDIN_FILENO > max_fd) {
                max_fd = STDIN_FILENO;
            }
        }

        int ready = select(max_fd + 1, &read_fds,
            NULL, NULL, NULL);
        if (ready == -1) {
            if (errno == EINTR) {
                clearerr(stdin);
                if (sigint_received) {
                    sigint_received = 0;
                    display_message("\n");
                    break;
                }
                continue;
            }
            close(sock_fd);
            return -1;
        }

        if (FD_ISSET(sock_fd, &read_fds)) {
            int read_result = read_from_socket(sock_fd, socket_buf,
                &inbuf);
            if (read_result == -1 || read_result == 1) {
                break;
            }

            char *message = NULL;
            while (get_message(&message, socket_buf, &inbuf) == 0) {
                display_message(message);
                display_message("\n");
                free(message);
            }
        }

        if (has_queued || FD_ISSET(STDIN_FILENO, &read_fds)) {
            int ret = 1;

            if (has_queued) {
                strncpy(input_buf, queued_buf, MAX_STR_LEN);
                input_buf[MAX_STR_LEN] = '\0';
                has_queued = 0;
            } else {
                ret = get_input(input_buf);
                if (ret == 0) {
                    display_message("\n");
                    break;
                }

                if (ret == -1) {
                    if (errno == EINTR) {
                        clearerr(stdin);
                        if (sigint_received) {
                            sigint_received = 0;
                            display_message("\n");
                            break;
                        }
                    }
                    continue;
                }
            }

            char *newline = strchr(input_buf, '\n');
            if (newline != NULL) {
                char *rest = newline + 1;
                *newline = '\0';

                if (*rest != '\0') {
                    strncpy(queued_buf, rest, MAX_STR_LEN);
                    queued_buf[MAX_STR_LEN] = '\0';
                    has_queued = 1;
                }
            }

            if (input_buf[0] == '\0') {
                break;
            }

            char *expanded_message = expand_token(table, input_buf);
            if (expanded_message == NULL) {
                display_error("ERROR: Expansion failed", "");
                continue;
            }

            if (strlen(expanded_message) >= 128) {
                display_error("ERROR: Message too long", "");
                free(expanded_message);
                continue;
            }

            if (write_message_to_socket(sock_fd, expanded_message) != 0) {
                free(expanded_message);
                break;
            }
            free(expanded_message);
        }
    }

    close(sock_fd);
    return 0;
}

void free_extra_tokens(char **extra_tokens, size_t token_count) {
    for (size_t i = 0; i < token_count; i++) {
        free(extra_tokens[i]);
    }
}

void remove_newline(char *s) {
    if (s == NULL) return;
    size_t n = strlen(s);

    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) {
        s[n - 1] = '\0';
        n--;
    }
}

int is_valid_variable_name(char *name, size_t len) {
    if (len == 0) return 0;
    if (!(isalpha(name[0]) || name[0] == '_')) return 0;

    for (size_t i = 1; i < len; i++) {
        if (!(isalnum(name[i]) || name[i] == '_')) return 0;
    }
    return 1;
}

int handle_assignment_statement(VariableTable *table, char *input_buf) {
    if (table == NULL || input_buf == NULL) return 0;

    for (char *p = input_buf; *p != '\0'; p++) {
        if (isspace(*p)) return 0;
    }
    char *equal = strchr(input_buf, '=');
    if (equal == NULL) return 0;
    if (equal == input_buf) return 0;

    size_t name_len = (size_t)(equal - input_buf);
    if (!is_valid_variable_name(input_buf, name_len)) return 0;

    *equal = '\0';
    char *name = input_buf;
    char *value = equal + 1;
    char *expanded_value = expand_token(table, value);

    if (expanded_value == NULL) {
        display_error("ERROR: Expansion failed", "");
        return 1;
    }
    truncate_token(expanded_value);

    if (set_variable(table, name, expanded_value) != 0) {
        display_error("ERROR: Failed to set variable: ", name);
    }

    free(expanded_value);
    return 1;
}

void close_pipe_fds(int (*pipe_fds)[2], size_t num_pipes) {
    if (pipe_fds == NULL) { return; }
    for (size_t i = 0; i < num_pipes; i++) {
        close(pipe_fds[i][0]);
        close(pipe_fds[i][1]);
    }
}

void wait_for_children(pid_t *child_pids, size_t num_children) {
    for (size_t i = 0; i < num_children; i++) {
        int status = 0;
        while (waitpid(child_pids[i], &status, 0) < 0) {
            if (errno != EINTR) { break; }
        }
    }
}

void run_pipeline_stage(VariableTable *table, char *stage_line) {
    char *token_arr[MAX_STR_LEN + 1] = {NULL};
    char *extra_tokens[MAX_STR_LEN + 1] = {NULL};
    size_t expanded_count = 0;
    size_t token_count = tokenize_input(stage_line, token_arr);

    for (size_t i = 0; i < token_count; i++) {
        extra_tokens[i] = expand_token(table, token_arr[i]);
        if (extra_tokens[i] == NULL) {
            display_error("ERROR: Expansion failed", "");
            free_extra_tokens(extra_tokens, expanded_count);
            _exit(1);
        }
        truncate_token(extra_tokens[i]);
        expanded_count++;
    }
    extra_tokens[token_count] = NULL;

    if (token_count == 0 || extra_tokens[0] == NULL ||
        extra_tokens[0][0] == '\0') {
        free_extra_tokens(extra_tokens, expanded_count);
        fflush(stdout);
        fflush(stderr);
        _exit(0);
    }

    bn_ptr builtin_fn = check_builtin(extra_tokens[0]);
    if (builtin_fn != NULL) {
        ssize_t err = builtin_fn(extra_tokens);
        free_extra_tokens(extra_tokens, expanded_count);
        fflush(stdout);
        fflush(stderr);

        if (err == -1) { _exit(1); }
        _exit(0);
    }

    int command_result = exec_external_command(extra_tokens);
    if (command_result == 1) {
        display_error("ERROR: Unknown command: ", extra_tokens[0]);
    } else {
        display_error("ERROR: Command failed: ", extra_tokens[0]);
    }

    free_extra_tokens(extra_tokens, expanded_count);
    fflush(stdout);
    fflush(stderr);
    _exit(1);
}

int run_foreground_pipeline(Pipeline *pipeline, VariableTable *table) {
    if (pipeline == NULL || table == NULL) { return -1; }
    if (pipeline->num_stages < 2) { return -1; }

    size_t num_pipes = pipeline->num_stages - 1;
    int (*pipe_fds)[2] = malloc(sizeof(int[2]) * num_pipes);
    pid_t *child_pids = malloc(sizeof(pid_t) * pipeline->num_stages);

    if (pipe_fds == NULL || child_pids == NULL) {
        free(pipe_fds);
        free(child_pids);
        return -1;
    }

    for (size_t i = 0; i < num_pipes; i++) {
        if (pipe(pipe_fds[i]) < 0) {
            for (size_t j = 0; j < i; j++) {
                close(pipe_fds[j][0]);
                close(pipe_fds[j][1]);
            }
            free(pipe_fds);
            free(child_pids);
            return -1;
        }
    }

    size_t started_children = 0;
    for (size_t i = 0; i < pipeline->num_stages; i++) {
        pid_t pid = fork();

        if (pid < 0) {
            close_pipe_fds(pipe_fds, num_pipes);
            wait_for_children(child_pids, started_children);
            free(pipe_fds);
            free(child_pids);
            return -1;
        }

        if (pid == 0) {
            if (i > 0) {
                dup2(pipe_fds[i - 1][0], STDIN_FILENO);
            }
            if (i < pipeline->num_stages - 1) {
                dup2(pipe_fds[i][1], STDOUT_FILENO);
            }

            close_pipe_fds(pipe_fds, num_pipes);
            free(pipe_fds);
            free(child_pids);
            run_pipeline_stage(table, pipeline->stage_lines[i]);
        }
        child_pids[i] = pid;
        started_children++;
    }

    close_pipe_fds(pipe_fds, num_pipes);
    wait_for_children(child_pids, pipeline->num_stages);
    free(pipe_fds);
    free(child_pids);
    return 0;
}

int start_background_job(Pipeline *pipeline, VariableTable *table,
    char *input_line, BackgroundJobList *job_list) {

    if (pipeline == NULL || table == NULL || input_line == NULL ||
        job_list == NULL) { return -1;}

    size_t num_pipes = 0;
    if (pipeline->num_stages > 0) {
        num_pipes = pipeline->num_stages - 1;
    }

    int (*pipe_fds)[2] = NULL;
    if (num_pipes > 0) {
        pipe_fds = malloc(sizeof(int[2]) * num_pipes);
        if (pipe_fds == NULL) { return -1; }
    }

    pid_t *child_pids = malloc(sizeof(pid_t) * pipeline->num_stages);
    if (child_pids == NULL) { return -1;}

    char *command_copy = copy_background_command(input_line);
    if (command_copy == NULL) {
        free(pipe_fds);
        free(child_pids);
        return -1;
    }

    for (size_t i = 0; i < num_pipes; i++) {
        if (pipe(pipe_fds[i]) < 0) {
            for (size_t j = 0; j < i; j++) {
                close(pipe_fds[j][0]);
                close(pipe_fds[j][1]);
            }
            free(pipe_fds);
            free(child_pids);
            free(command_copy);
            return -1;
        }
    }

    size_t started_children = 0;
    for (size_t i = 0; i < pipeline->num_stages; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            close_pipe_fds(pipe_fds, num_pipes);
            wait_for_children(child_pids, started_children);
            free(pipe_fds);
            free(child_pids);
            free(command_copy);
            return -1;
        }
        if (pid == 0) {
            if (i == 0) {
                redirect_background_stdin();
            } else {
                dup2(pipe_fds[i - 1][0], STDIN_FILENO);
            }

            if (i < pipeline->num_stages - 1) {
                dup2(pipe_fds[i][1], STDOUT_FILENO);
            }
            close_pipe_fds(pipe_fds, num_pipes);
            free(pipe_fds);
            free(child_pids);
            run_pipeline_stage(table, pipeline->stage_lines[i]);
        }
        child_pids[i] = pid;
        started_children++;
    }
    close_pipe_fds(pipe_fds, num_pipes);
    free(pipe_fds);

    if (add_background_job(job_list, child_pids, pipeline->num_stages,
        child_pids[0], command_copy) != 0) {
        for (size_t i = 0; i < pipeline->num_stages; i++) {
            kill(child_pids[i], SIGKILL);
        }
        wait_for_children(child_pids, pipeline->num_stages);
        free(child_pids);
        free(command_copy);
        return -1;
    }

    for (size_t i = 0; i < pipeline->num_stages; i++) {
        kill(child_pids[i], SIGCONT);
    }

    return 0;
}

void handle_sigchld(int sig) {
    (void) sig;
    background_child_finished = 1;
}

void handle_sigint(int sig) {
    (void) sig;
    sigint_received = 1;
}

int setup_sigchld_handler(void) {
    struct sigaction sa;
    sa.sa_handler = handle_sigchld;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    if (sigaction(SIGCHLD, &sa, NULL) < 0) { return -1; }
    return 0;
}

int setup_sigint_handler(void) {
    struct sigaction sa;
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) < 0) { return -1; }
    return 0;
}

void print_shell_processes(void) {
    for (size_t i = 0; i < background_job_list.len; i++) {
        BackgroundJob *job = &background_job_list.jobs[i];

        Pipeline pipeline;
        if (parse_pipeline_line(job->command_line, &pipeline)
            != 0) { continue; }

        for (size_t j = 0; j < pipeline.num_stages &&
            j < job->num_pids; j++) {
            if (job->pids[j] <= 0) { continue; }

            char *stage_tokens[MAX_STR_LEN + 1] = {NULL};
            size_t token_count = tokenize_input(pipeline.stage_lines[j],
                stage_tokens);

            if (token_count == 0 || stage_tokens[0] == NULL) { continue; }

            char output_line[256];
            snprintf(output_line, sizeof(output_line),
                "%s %d\n", stage_tokens[0], job->pids[j]);
            display_message(output_line);
            fflush(stdout);
        }
        free_pipeline(&pipeline);
    }
}

// You can remove __attribute__((unused)) once argc and argv are used.
int main(__attribute__((unused)) int argc, 
         __attribute__((unused)) char* argv[]) {
    char *prompt = "mysh$ ";

    char input_buf[MAX_STR_LEN + 1];
    input_buf[MAX_STR_LEN] = '\0';
    char *token_arr[MAX_STR_LEN + 1] = {NULL};

    char queued_buf[MAX_STR_LEN + 1];
    queued_buf[0] = '\0';
    int has_queued = 0;

    VariableTable variable_table;
    init_variable_table(&variable_table);
    init_background_job_list(&background_job_list);

    if (setup_sigchld_handler() != 0) {
        display_error("ERROR: Failed to set signal handler", "");
        free_background_job_list(&background_job_list);
        free_variable_table(&variable_table);
        return 1;
    }

    if (setup_sigint_handler() != 0) {
        display_error("ERROR: Failed to set signal handler", "");
        free_background_job_list(&background_job_list);
        free_variable_table(&variable_table);
        return 1;
    }

    struct listen_sock server;
    server.addr = NULL;
    server.sock_fd = -1;
    int server_running = 0;
    int server_port = -1;

    ServerClient *server_clients = NULL;
    int next_client_id = 1;
    int prompt_displayed = 0;
    int shell_input = isatty(STDIN_FILENO);

    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        display_error("ERROR: Failed to set signal handler", "");
        close_server_socket(&server, &server_running, &server_clients);
        server_port = -1;
        free_background_job_list(&background_job_list);
        free_variable_table(&variable_table);
        return 1;
    }

    while (1) {
        if (background_child_finished) {
            reap_finished_background_jobs(&background_job_list);
            background_child_finished = 0;
        }
        // Prompt and input tokenization

        // Display the prompt via the display_message function.

        if (!prompt_displayed && (shell_input || !server_running)) {
            display_message(prompt);
            fflush(stdout);
            prompt_displayed = 1;
        }


        int ret = 1;
        if (has_queued) {
            strncpy(input_buf, queued_buf, MAX_STR_LEN);
            input_buf[MAX_STR_LEN] = '\0';
            has_queued = 0;
        } else {
            fd_set read_fds;
            FD_ZERO(&read_fds);
            FD_SET(STDIN_FILENO, &read_fds);

            int max_fd = STDIN_FILENO;
            if (server_running) {
                FD_SET(server.sock_fd, &read_fds);
                if (server.sock_fd > max_fd) {
                    max_fd = server.sock_fd;
                }
            }

            ServerClient *curr_client = server_clients;
            while (curr_client != NULL) {
                FD_SET(curr_client->sock_fd, &read_fds);
                if (curr_client->sock_fd >max_fd) {
                    max_fd = curr_client->sock_fd;
                }
                curr_client = curr_client->next;
            }

            int ready = select(max_fd + 1, &read_fds,
                NULL, NULL, NULL);

            if (ready == -1) {
                if (errno == EINTR) {
                    clearerr(stdin);
                    if (background_child_finished) {
                        reap_finished_background_jobs(&background_job_list);
                        background_child_finished = 0;
                    }
                    if (sigint_received) {
                        sigint_received = 0;
                        display_message("\n");
                        prompt_displayed = 0;
                    }
                }
                continue;
            }

            if (server_running && FD_ISSET(server.sock_fd, &read_fds)) {
                accept_server_client(&server, &server_clients,
                    &next_client_id);
            }

            int ready_client_fds[FD_SETSIZE];
            int ready_client_count = 0;
            ServerClient *ready_scan_client = server_clients;
            while (ready_scan_client != NULL) {
                if (FD_ISSET(ready_scan_client->sock_fd, &read_fds)) {
                    ready_client_fds[ready_client_count] =
                        ready_scan_client->sock_fd;
                    ready_client_count++;
                }
                ready_scan_client = ready_scan_client->next;
            }

            for (int i = 0; i < ready_client_count; i++) {
                ServerClient *ready_client = find_server_client(
                    server_clients, ready_client_fds[i]);
                if (ready_client != NULL) {
                    handle_server_client_input(&server_clients,
                        ready_client, &prompt_displayed, shell_input);
                }
            }

            if (FD_ISSET(STDIN_FILENO, &read_fds)) {
                ret = get_input(input_buf);
                if (ret == 0) {
                    display_message("\n");
                    break;
                }
                if (ret == -1) {
                    if (errno == EINTR) {
                        clearerr(stdin);
                        if (background_child_finished) {
                            reap_finished_background_jobs(
                                &background_job_list);
                            background_child_finished = 0;
                        }
                        if (sigint_received) {
                            sigint_received = 0;
                            display_message("\n");
                            prompt_displayed = 0;
                        }
                    }
                    continue;
                }
            } else {
                continue;
            }
        }
        if (shell_input || !server_running) {
            prompt_displayed = 0;
        }

        char *newline = strchr(input_buf, '\n');
        if (newline != NULL) {
            char *rest = newline + 1;
            *newline = '\0';

            if (*rest != '\0') {
                strncpy(queued_buf, rest, MAX_STR_LEN);
                queued_buf[MAX_STR_LEN] = '\0';
                has_queued = 1;
            }
        }

        remove_newline(input_buf);

        Pipeline pipeline;
        int parse_result = parse_pipeline_line(input_buf, &pipeline);
        if (parse_result != 0) {
            display_error("ERROR: Invalid command", "");
            continue;
        }
        if (pipeline.num_stages == 0) {
            free_pipeline(&pipeline);
            continue;
        }

        if (pipeline.run_in_background || pipeline.num_stages > 1 ) {
          int invalid_network_command = 0;
          for (size_t i = 0; i < pipeline.num_stages; i++) {
                char stage_copy[MAX_STR_LEN + 1];
                strncpy(stage_copy, pipeline.stage_lines[i],
                    MAX_STR_LEN);
                stage_copy[MAX_STR_LEN] = '\0';
                char *network_tokens[MAX_STR_LEN + 1] = {NULL};
                size_t network_count = tokenize_input(stage_copy,
                    network_tokens);

                if (network_count > 0 &&
                    (strcmp(network_tokens[0], "start-server") == 0 ||
                        strcmp(network_tokens[0], "close-server") == 0)) {
                    invalid_network_command = 1;
                    break;
                }
            }
            if (invalid_network_command) {
                display_error("ERROR: Invalid command", "");
                free_pipeline(&pipeline);
                continue;
            }
        }

        if (pipeline.run_in_background) {
            int background_result = start_background_job(&pipeline,
                &variable_table, input_buf, &background_job_list);
            free_pipeline(&pipeline);

            if (background_result != 0) {
                display_error("ERROR: Background job failed", "");
            }
            continue;
        }

        if (pipeline.num_stages > 1) {
            int pipeline_result = run_foreground_pipeline(&pipeline,
                &variable_table);
            free_pipeline(&pipeline);

            if (pipeline_result != 0) {
                display_error("ERROR: Pipeline failed", "");
            }
            continue;
        }

        if (handle_assignment_statement(&variable_table,
            pipeline.stage_lines[0])) {
            free_pipeline(&pipeline);
            continue;
        }

        size_t token_count = tokenize_input(pipeline.stage_lines[0],
            token_arr);
        char *extra_tokens[MAX_STR_LEN + 1] = {NULL};
        int expansion_failed = 0;
        size_t expanded_count = 0;

        for (size_t i = 0; i < token_count; i++) {
            extra_tokens[i] = expand_token(&variable_table, token_arr[i]);
            if (extra_tokens[i] == NULL) {
                expansion_failed = 1;
                break;
            }
            truncate_token(extra_tokens[i]);
            expanded_count++;
        }
        extra_tokens[token_count] = NULL;

        if (expansion_failed) {
            display_error("ERROR: Expansion failed", "");
            free_extra_tokens(extra_tokens, expanded_count);
            free_pipeline(&pipeline);
            continue;
        }

        if (token_count == 0 || extra_tokens[0] == NULL ||
            extra_tokens[0][0] == '\0') {
            free_extra_tokens(extra_tokens, expanded_count);
            free_pipeline(&pipeline);
            continue;
        }

        if (strcmp(extra_tokens[0], "start-server") == 0) {
            if (extra_tokens[1] == NULL) {
                display_error("ERROR: No port provided", "");
            } else {
                if (server_running) {
                    close_server_socket(&server, &server_running,
                        &server_clients);
                    server_port = -1;
                }
                int port_number = atoi(extra_tokens[1]);
                if (try_setup_server_socket(&server, port_number) != 0) {
                    display_error("ERROR: Could not start server", "");
                } else {
                    server_running = 1;
                    server_port = port_number;
                    next_client_id = 1;
                }
            }
            free_extra_tokens(extra_tokens, expanded_count);
            free_pipeline(&pipeline);
            continue;
        }

        if (strcmp(extra_tokens[0], "close-server") == 0) {
            if (server_running) {
                close_server_socket(&server, &server_running,
                       &server_clients);
                server_port = -1;
            }
            free_extra_tokens(extra_tokens, expanded_count);
            free_pipeline(&pipeline);
            continue;
        }

        if (strcmp(extra_tokens[0], "send") == 0) {
            if (extra_tokens[1] == NULL) {
                display_error("ERROR: No port provided", "");
            } else if (extra_tokens[2] == NULL) {
                display_error("ERROR: No hostname provided", "");
            } else {
                char *message = join_send_message(extra_tokens, 3);
                if (message != NULL) {
                    if (strlen(message) >= 128) {
                        display_error("ERROR: Message too long", "");
                    } else if (server_running &&
                        atoi(extra_tokens[1]) == server_port &&
                        hostname_is_local(extra_tokens[2])) {
                        send_local_server_message(&server_clients,
                            &next_client_id, message, &prompt_displayed,
                            shell_input);
                    } else if (send_one_message(extra_tokens[1],
                        extra_tokens[2], message) != 0) {
                        display_error("ERROR: Could not send message",
                            "");
                    }
                    free(message);
                }
            }

            free_extra_tokens(extra_tokens, expanded_count);
            free_pipeline(&pipeline);
            continue;
        }

        if (strcmp(extra_tokens[0], "start-client") == 0) {
            if (extra_tokens[1] == NULL) {
                display_error("ERROR: No port provided", "");
            } else if (extra_tokens[2] == NULL) {
                display_error("ERROR: No hostname provided", "");
            } else {
                run_client_session(extra_tokens[1],
                    extra_tokens[2], &variable_table);
            }

            free_extra_tokens(extra_tokens, expanded_count);
            free_pipeline(&pipeline);
            continue;
        }

        if (strcmp(extra_tokens[0], "exit") == 0) {
            free_extra_tokens(extra_tokens, expanded_count);
            free_pipeline(&pipeline);
            break;
        }

        bn_ptr builtin_fn = check_builtin(extra_tokens[0]);
        if (builtin_fn != NULL) {
            ssize_t err = builtin_fn(extra_tokens);
            if (err == -1) {
                display_error("ERROR: Builtin failed: ",
                    extra_tokens[0]);
            }
        } else {
            int command_result = run_external_command(extra_tokens);
            if (command_result == 1) {
                display_error("ERROR: Unknown command: ",
                    extra_tokens[0]);
            } else if (command_result == -1) {
                display_error("ERROR: Command failed: ",
                    extra_tokens[0]);
            }
        }
        free_extra_tokens(extra_tokens, expanded_count);
        free_pipeline(&pipeline);
    }

    if (server_running) {
        close_server_socket(&server, &server_running,
            &server_clients);
        server_port = -1;
    }

    free_background_job_list(&background_job_list);
    free_variable_table(&variable_table);

    return 0;
}
