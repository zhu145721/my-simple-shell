#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "signals.h"
#include "parser.h"
#include "executor.h"
#include "utils.h"

int main(void) {
    shell_install_signal_handlers();

    char *line = NULL;
    size_t cap = 0;

    while (1) {
        print_prompt();
        ssize_t n = getline(&line, &cap, stdin);
        if (n < 0) {
            if (errno == EINTR) {
                clearerr(stdin);
                continue;
            }
            printf("\n");
            break;
        }
        trim_trailing_newline(line);
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') continue;

        int ntok = 0;
        char **toks = tokenize(line, &ntok);
        if (!toks) { perror("tokenize"); continue; }
        if (ntok == 0) { free_tokens(toks); continue; }

        Pipeline pl = {0};
        if (parse_pipeline(toks, ntok, &pl) != 0) {
            free_tokens(toks);
            free_pipeline(&pl);
            continue;
        }
        free_tokens(toks);

        run_pipeline(&pl);
        free_pipeline(&pl);
    }

    free(line);
    return 0;
}
