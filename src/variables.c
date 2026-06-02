#include "variables.h"
#include <stdlib.h>
#include <string.h>

char *copy_string(char *s) {
  if (s == NULL) return NULL;
  size_t len_s = strlen(s) + 1;
  char *copy = (char *) malloc(len_s);
  if (copy == NULL) return NULL;
  memcpy(copy, s, len_s);
  return copy;
}

long find_variable_index(VariableTable *table, char *name) {
  if (table == NULL || name == NULL) return -1;

  for (size_t i = 0; i < table->len; i++) {
    if (strcmp(table->items[i].name, name) == 0) {
      return (long)i;
    }
  }
  return -1;
}

int check_table_size(VariableTable *table, size_t range) {
  if (table->size >= range) return 0;

  size_t new_size;
  if (table->size == 0) {
    new_size = 8;
  } else {
    new_size = table->size;
  }

  while (new_size < range) {
    new_size = new_size * 2;
  }
  Variable *new_items = (Variable *)realloc(table->items, sizeof(Variable) * new_size);
  if (new_items == NULL) return -1;

  for (size_t i = table->size; i < new_size; i++) {
    new_items[i].name = NULL;
    new_items[i].value = NULL;
  }
  table->items = new_items;
  table->size = new_size;
  return 0;
}

void init_variable_table(VariableTable *table) {
  table->items = NULL;
  table->len = 0;
  table->size = 0;
}

void free_variable_table(VariableTable *table) {
  if (table == NULL) return;

  for (size_t i = 0; i < table->len; i++) {
    free(table->items[i].name);
    free(table->items[i].value);
  }
  free(table->items);
  table->items = NULL;
  table->len = 0;
  table->size = 0;
}

int set_variable(VariableTable *table, char *name, char *value) {
  if (table == NULL || name == NULL || name[0] == '\0') return -1;
  long index = find_variable_index(table, name);

  if (index >= 0) {
    char *new_value = copy_string(value);
    if (new_value == NULL) return -1;

    free(table->items[index].value);
    table->items[index].value = new_value;
    return 0;
  }

  if (check_table_size(table, table->len + 1) != 0) return -1;
  char *new_name = copy_string(name);
  char *new_value = copy_string(value);

  if (new_name == NULL || new_value == NULL) {
    free(new_name);
    free(new_value);
    return -1;
  }

  table->items[table->len].name = new_name;
  table->items[table->len].value = new_value;
  table->len++;
  return 0;
}

char *get_variable(VariableTable *table, char *name) {
  long index = find_variable_index(table, name);
  if (index < 0) return NULL;
  return table->items[index].value;
}


