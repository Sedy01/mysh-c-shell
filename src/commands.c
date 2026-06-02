#include "commands.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>


void init_pipeline(Pipeline *pipeline) {
  pipeline->stage_lines = NULL;
  pipeline->num_stages = 0;
  pipeline->run_in_background = 0;
}

int is_blank_range(char *start,  size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (!isspace((unsigned char) start[i])) {
      return 0;
    }
  }
  return 1;
}

char *copy_trimmed_range(char *start, size_t len) {
  while (len > 0 && isspace((unsigned char) *start)) {
    start++;
    len--;
  }

  while (len > 0 && isspace((unsigned char) start[len - 1])) {
    len--;
  }

  char *copy = malloc(len + 1);
  if (copy == NULL) { return NULL; }

  memcpy(copy, start, len);
  copy[len] = '\0';
  return copy;
}

int add_stage(Pipeline *pipeline, char *start, size_t len) {
  char *stage = copy_trimmed_range(start, len);
  if (stage == NULL) { return -1; }
  if (stage[0] == '\0') {
    free(stage);
    return -1;
  }

  char **new_stage_lines = realloc(pipeline->stage_lines,
    sizeof(char *) * (pipeline->num_stages + 1));
  if (new_stage_lines == NULL ) {
    free(stage);
    return -1;
  }

  pipeline->stage_lines = new_stage_lines;
  pipeline->stage_lines[pipeline->num_stages] = stage;
  pipeline->num_stages++;
  return 0;
}

int has_background_suffix(char *line, size_t *content_len) {
  size_t len = strlen(line);

  while (len > 0 && isspace((unsigned char) line[len - 1])) {
    len--;
  }

  if (len == 0) {
    *content_len = 0;
    return 0;
  }
  if (line[len - 1] != '&') {
    *content_len = len;
    return 0;
  }
  len--;

  while (len > 0 && isspace((unsigned char) line[len - 1])) {
    len--;
  }

  *content_len = len;
  return 1;
}

int parse_pipeline_line(char *input_line, Pipeline *pipeline) {
  if (input_line == NULL || pipeline == NULL ) { return -1; }

  init_pipeline(pipeline);
  size_t content_len = 0;
  pipeline->run_in_background = has_background_suffix(input_line,
    &content_len);

  if (content_len == 0) {
    if (pipeline->run_in_background) {
      return -1;
    }
    return 0;
  }
  if (is_blank_range(input_line, content_len)) { return 0; }

  size_t stage_start = 0;
  for (size_t i = 0; i <= content_len; i++) {
    if (i == content_len || input_line[i] == '|') {
      if (add_stage(pipeline, input_line + stage_start, i - stage_start)
         != 0) {
        free_pipeline(pipeline);
        return -1;
      }
      stage_start = i + 1;
    }
  }
  return 0;
}

void free_pipeline(Pipeline *pipeline) {
  if (pipeline == NULL) { return; }
  for (size_t i = 0; i < pipeline->num_stages; i++) {
    free(pipeline->stage_lines[i]);
  }

  free(pipeline->stage_lines);
  pipeline->stage_lines = NULL;
  pipeline->num_stages = 0;
  pipeline->run_in_background = 0;
}

int build_exec_path(char *command, char *path_buf, size_t path_buf_size) {
  char *search_dirs[] = {"/bin", "/usr/bin"};
  size_t num_dirs = 2;

  for (size_t i = 0; i < num_dirs; i++) {
    int written = snprintf(path_buf, path_buf_size, "%s/%s",
      search_dirs[i], command);
    if (written < 0 || (size_t) written >= path_buf_size) {
      continue;
    }
    if (access(path_buf, X_OK) == 0) { return 0; }
  }

  return -1;
}

int run_external_command(char **token_arr) {
  if (token_arr == NULL || token_arr[0] == NULL) { return 1; }

  char exec_path[512];
  if (build_exec_path(token_arr[0], exec_path,
    sizeof(exec_path)) != 0) {
    return 1;
  }

  pid_t pid = fork();
  if (pid < 0) { return -1; }

  if (pid == 0) {
    execv(exec_path, token_arr);
    _exit(1);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      return -1;
    }
  }

  return 0;
}

int exec_external_command(char **token_arr) {
  if (token_arr == NULL || token_arr[0] == NULL) {
    return 1;
  }

  char exec_path[512];
  if (build_exec_path(token_arr[0], exec_path,
    sizeof(exec_path)) != 0) {
    return 1;
  }

  execv(exec_path, token_arr);
  return -1;
}
