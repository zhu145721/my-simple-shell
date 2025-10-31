#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "utils.h"

void trim_trailing_newline(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    if (n && s[n-1] == '\n') s[n-1] = '\0';
}

void print_prompt(void) {
    char cwd[4096];
    if (getcwd(cwd, sizeof(cwd))) {
        char *base = strrchr(cwd, '/');
        base = base ? base + 1 : cwd;
        fprintf(stdout, "%s$ ", base);
    } else {
        fprintf(stdout, "myshell$ ");
    }
    fflush(stdout);
}
