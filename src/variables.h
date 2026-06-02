#ifndef VARIABLES_H
#define VARIABLES_H

#include <stddef.h>

typedef struct {
  char *name;
  char *value;
} Variable;

typedef struct {
  Variable *items;
  size_t len;
  size_t size;
} VariableTable;

void init_variable_table(VariableTable *table);
void free_variable_table(VariableTable *table);

int set_variable(VariableTable *table, char *name, char *value);
char *get_variable(VariableTable *table, char *name);

#endif