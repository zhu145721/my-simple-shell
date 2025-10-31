#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "parser.h"

static Command make_command(void) {
    Command c = {0};
    c.argv = NULL;
    c.argc = 0;
    c.in_file = NULL;
    c.out_file = NULL;
    c.out_mode = R_NONE;
    c.err_file = NULL;
    c.err_mode = R_NONE;
    return c;
}

void free_pipeline(Pipeline *pl) {
    if (!pl) return;
    for (int i = 0; i < pl->count; ++i) {
        Command *c = &pl->cmds[i];
        for (int j = 0; j < c->argc; ++j) free(c->argv[j]);
        free(c->argv);
        free(c->in_file);
        free(c->out_file);
        free(c->err_file);
    }
    free(pl->cmds);
    pl->cmds = NULL;
    pl->count = 0;
}

static int append_arg(Command *c, const char *arg) {
    char **newv = realloc(c->argv, (c->argc + 2) * sizeof(char*));
    if (!newv) return -1;
    c->argv = newv;
    c->argv[c->argc] = strdup(arg);
    if (!c->argv[c->argc]) return -1;
    c->argc++;
    c->argv[c->argc] = NULL;
    return 0;
}

char **tokenize(const char *line, int *out_count) {
    size_t cap = 16, cnt = 0;
    char **tokens = malloc(cap * sizeof(char*));
    if (!tokens) return NULL;

    const char *p = line;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;

        if (p[0] == '>' && p[1] == '>') {
            if (cnt+1 >= cap) { cap*=2; tokens = realloc(tokens, cap*sizeof(char*)); }
            tokens[cnt++] = strndup(">>", 2);
            p += 2;
            continue;
        }
        if (p[0] == '2' && p[1] == '>') {
            if (p[2] == '>') {
                if (cnt+1 >= cap) { cap*=2; tokens = realloc(tokens, cap*sizeof(char*)); }
                tokens[cnt++] = strndup("2>>", 3);
                p += 3;
                continue;
            } else {
                if (cnt+1 >= cap) { cap*=2; tokens = realloc(tokens, cap*sizeof(char*)); }
                tokens[cnt++] = strndup("2>", 2);
                p += 2;
                continue;
            }
        }

        if (*p == '|' || *p == '<' || *p == '>' || *p == '&') {
            if (cnt+1 >= cap) { cap*=2; tokens = realloc(tokens, cap*sizeof(char*)); }
            tokens[cnt++] = strndup(p, 1);
            p++;
            continue;
        }

        char buf[4096];
        size_t bi = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '|' && *p != '<' && *p != '>' && *p != '&') {
            if (*p == '\'' || *p == '"') {
                char quote = *p++;
                while (*p && *p != quote) {
                    if (bi < sizeof(buf)-1) buf[bi++] = *p;
                    p++;
                }
                if (*p == quote) p++;
            } else if (p[0] == '2' && (p[1] == '>')) {
                break;
            } else if (p[0] == '>' && p[1] == '>') {
                break;
            } else {
                if (bi < sizeof(buf)-1) buf[bi++] = *p;
                p++;
            }
        }
        buf[bi] = '\0';
        if (bi > 0) {
            if (cnt+1 >= cap) { cap*=2; tokens = realloc(tokens, cap*sizeof(char*)); }
            tokens[cnt++] = strdup(buf);
        }
    }

    if (cnt+1 >= cap) { cap*=2; tokens = realloc(tokens, cap*sizeof(char*)); }
    tokens[cnt] = NULL;
    if (out_count) *out_count = (int)cnt;
    return tokens;
}

void free_tokens(char **toks) {
    if (!toks) return;
    for (size_t i = 0; toks[i]; ++i) free(toks[i]);
    free(toks);
}

static int start_new_cmd(Pipeline *out, int *cap) {
    if (out->count >= *cap) {
        int newcap = (*cap == 0) ? 2 : (*cap * 2);
        Command *nc = realloc(out->cmds, newcap * sizeof(Command));
        if (!nc) return -1;
        out->cmds = nc;
        *cap = newcap;
    }
    out->cmds[out->count] = make_command();
    out->count++;
    return 0;
}

int parse_pipeline(char **toks, int ntok, Pipeline *out) {
    out->cmds = NULL; out->count = 0; out->background = 0;
    int cap = 0;

    if (start_new_cmd(out, &cap) != 0) return -1;

    Command *cur = &out->cmds[out->count-1];
    for (int i = 0; i < ntok; ++i) {
        char *t = toks[i];
        if (strcmp(t, "|") == 0) {
            if (cur->argc == 0) {
                fprintf(stderr, "syntax error: '|' needs command on both sides\n");
                return -1;
            }
            if (start_new_cmd(out, &cap) != 0) return -1;
            cur = &out->cmds[out->count-1];
            continue;
        }
        if (strcmp(t, "&") == 0) {
            if (i != ntok-1) {
                fprintf(stderr, "syntax error: '&' must be at end\n");
                return -1;
            }
            out->background = 1;
            continue;
        }
        if (strcmp(t, "<") == 0) {
            if (i+1 >= ntok) { fprintf(stderr, "syntax error: '<' needs a file\n"); return -1; }
            free(cur->in_file); cur->in_file = strdup(toks[++i]);
            continue;
        }
        if (strcmp(t, ">>") == 0 || strcmp(t, ">") == 0) {
            if (i+1 >= ntok) { fprintf(stderr, "syntax error: '>' needs a file\n"); return -1; }
            free(cur->out_file); cur->out_file = strdup(toks[++i]);
            cur->out_mode = (t[1] == '>') ? R_APPEND : R_TRUNC;
            continue;
        }
        if (strcmp(t, "2>>") == 0 || strcmp(t, "2>") == 0) {
            if (i+1 >= ntok) { fprintf(stderr, "syntax error: '2>' needs a file\n"); return -1; }
            free(cur->err_file); cur->err_file = strdup(toks[++i]);
            cur->err_mode = (strlen(t) == 3) ? R_APPEND : R_TRUNC;
            continue;
        }
        if (append_arg(cur, t) != 0) return -1;
    }

    for (int i = 0; i < out->count; ++i) {
        if (out->cmds[i].argc == 0) {
            fprintf(stderr, "syntax error: empty command in pipeline\n");
            return -1;
        }
    }

    return 0;
}
