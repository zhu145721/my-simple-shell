#ifndef MYSHELL_COMMON_H
#define MYSHELL_COMMON_H

#include <stdbool.h>

typedef enum { R_NONE = 0, R_TRUNC, R_APPEND } redirect_mode_t;

typedef struct {
    char **argv;     // null-terminated
    int argc;
    char *in_file;
    char *out_file;
    redirect_mode_t out_mode;
    char *err_file;
    redirect_mode_t err_mode;
} Command;

typedef struct {
    Command *cmds;
    int count;      // number of commands in pipeline
    int background; // 1 if ends with &
} Pipeline;

#endif // MYSHELL_COMMON_H
