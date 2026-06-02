#ifndef COMMANDS_H
#define COMMANDS_H

#include <stddef.h>

typedef struct {
  char **stage_lines;
  size_t num_stages;
  int run_in_background;
} Pipeline;

int parse_pipeline_line(char *input_line, Pipeline *pipeline);
void free_pipeline(Pipeline *pipeline);
int run_external_command(char **token_arr);
int exec_external_command(char **token_arr);

#endif