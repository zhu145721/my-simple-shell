#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

// ------------------------------
// Simple Shell with: REPL, parse, execute, pipes, redirection, background, signals
// Limitations: minimal quoting, no variable expansion, no job control (tcsetpgrp),
// redirection operators supported: <, >, >>, 2>, 2>>; background via & (only at end)
// Builtins: cd, exit
// ------------------------------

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
    int count;     // number of commands in pipeline
    int background; // 1 if ends with &
} Pipeline;

static volatile sig_atomic_t g_interrupted = 0; // set when SIGINT received

static void sigint_handler(int signo) {
    (void)signo;
    g_interrupted = 1;
    // Write a newline to keep prompt clean (async-signal-safe)
    const char nl = '\n';
    write(STDOUT_FILENO, &nl, 1);
}

static void sigchld_handler(int signo) {
    (void)signo;
    int saved = errno;
    // Reap all finished children to avoid zombies
    while (1) {
        int status;
        pid_t pid = waitpid(-1, &status, WNOHANG);
        if (pid <= 0) break;
    }
    errno = saved;
}

static void trim_trailing_newline(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    if (n && s[n-1] == '\n') s[n-1] = '\0';
}

// Tokenizer: supports words with single or double quotes; special operators: |, <, >, >>, 2>, 2>>, &
// Returns NULL-terminated array of tokens. Caller must free tokens and the array.
static char **tokenize(const char *line, int *out_count) {
    size_t cap = 16, cnt = 0;
    char **tokens = malloc(cap * sizeof(char*));
    if (!tokens) return NULL;

    const char *p = line;
    while (*p) {
        // Skip spaces
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;

        // Special two-char operators first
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

        // Single-char operators
        if (*p == '|' || *p == '<' || *p == '>' || *p == '&') {
            if (cnt+1 >= cap) { cap*=2; tokens = realloc(tokens, cap*sizeof(char*)); }
            tokens[cnt++] = strndup(p, 1);
            p++;
            continue;
        }

        // Word (with optional quotes)
        char buf[4096];
        size_t bi = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '|' && *p != '<' && *p != '>' && *p != '&') {
            if (*p == '\'' || *p == '"') {
                char quote = *p++;
                while (*p && *p != quote) {
                    if (bi < sizeof(buf)-1) buf[bi++] = *p;
                    p++;
                }
                if (*p == quote) p++; // consume closing quote
            } else if (p[0] == '2' && (p[1] == '>')) {
                // Stop word before redirection operator embedded without space (we only support spaced form)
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

static void free_tokens(char **toks) {
    if (!toks) return;
    for (size_t i = 0; toks[i]; ++i) free(toks[i]);
    free(toks);
}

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

static void free_command(Command *c) {
    if (!c) return;
    for (int i = 0; i < c->argc; ++i) free(c->argv[i]);
    free(c->argv);
    free(c->in_file);
    free(c->out_file);
    free(c->err_file);
}

static void free_pipeline(Pipeline *pl) {
    if (!pl) return;
    for (int i = 0; i < pl->count; ++i) free_command(&pl->cmds[i]);
    free(pl->cmds);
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

// Parse tokens into a pipeline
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

static int parse_pipeline(char **toks, int ntok, Pipeline *out) {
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
            cur->err_mode = (strlen(t) == 3) ? R_APPEND : R_TRUNC; // 2>> len=3
            continue;
        }
        // normal arg
        if (append_arg(cur, t) != 0) return -1;
    }

    // Remove empty trailing command if any (shouldn't happen)
    for (int i = 0; i < out->count; ++i) {
        if (out->cmds[i].argc == 0) {
            fprintf(stderr, "syntax error: empty command in pipeline\n");
            return -1;
        }
    }

    return 0;
}

static int open_redirect_file(const char *path, redirect_mode_t mode, int is_write, int for_stderr) {
    int flags = 0;
    if (is_write) {
        flags = O_WRONLY | O_CREAT | (mode == R_APPEND ? O_APPEND : O_TRUNC);
    } else {
        flags = O_RDONLY;
    }
    int fd = open(path, flags, 0644);
    if (fd < 0) {
        fprintf(stderr, "open %s for %s failed: %s\n", path, is_write ? (mode==R_APPEND?"append":"write") : "read", strerror(errno));
        return -1;
    }
    (void)for_stderr;
    return fd;
}

static int run_pipeline(Pipeline *pl) {
    // Builtins only apply to single command without pipeline
    if (pl->count == 1) {
        Command *c = &pl->cmds[0];
        if (strcmp(c->argv[0], "cd") == 0) {
            const char *dir = c->argc > 1 ? c->argv[1] : getenv("HOME");
            if (!dir) dir = ".";
            if (chdir(dir) != 0) perror("cd");
            return 0;
        }
        if (strcmp(c->argv[0], "exit") == 0) {
            exit(0);
        }
    }

    int n = pl->count;
    int pipes_needed = n - 1;
    int (*pipes)[2] = NULL;
    if (pipes_needed > 0) {
        pipes = calloc(pipes_needed, sizeof(int[2]));
        if (!pipes) { perror("calloc pipes"); return -1; }
        for (int i = 0; i < pipes_needed; ++i) {
            if (pipe(pipes[i]) != 0) {
                perror("pipe");
                return -1;
            }
        }
    }

    pid_t *pids = calloc(n, sizeof(pid_t));
    if (!pids) { perror("calloc pids"); return -1; }

    for (int i = 0; i < n; ++i) {
        pid_t pid = fork();
        if (pid < 0) { perror("fork"); return -1; }
        if (pid == 0) {
            // Child: restore default SIGINT
            struct sigaction sa;
            memset(&sa, 0, sizeof(sa));
            sa.sa_handler = SIG_DFL;
            sigaction(SIGINT, &sa, NULL);

            // Setup pipes
            if (i > 0) {
                if (dup2(pipes[i-1][0], STDIN_FILENO) < 0) { perror("dup2 in"); _exit(127); }
            }
            if (i < n-1) {
                if (dup2(pipes[i][1], STDOUT_FILENO) < 0) { perror("dup2 out"); _exit(127); }
            }
            // Close all pipe fds
            if (pipes) {
                for (int k = 0; k < pipes_needed; ++k) {
                    close(pipes[k][0]);
                    close(pipes[k][1]);
                }
            }

            // Redirections
            Command *c = &pl->cmds[i];
            if (c->in_file) {
                int fd = open_redirect_file(c->in_file, R_NONE, 0, 0);
                if (fd < 0) _exit(127);
                if (dup2(fd, STDIN_FILENO) < 0) { perror("dup2 <"); _exit(127); }
                close(fd);
            }
            if (c->out_file) {
                int fd = open_redirect_file(c->out_file, c->out_mode, 1, 0);
                if (fd < 0) _exit(127);
                if (dup2(fd, STDOUT_FILENO) < 0) { perror("dup2 >"); _exit(127); }
                close(fd);
            }
            if (c->err_file) {
                int fd = open_redirect_file(c->err_file, c->err_mode, 1, 1);
                if (fd < 0) _exit(127);
                if (dup2(fd, STDERR_FILENO) < 0) { perror("dup2 2>"); _exit(127); }
                close(fd);
            }

            // Exec
            execvp(pl->cmds[i].argv[0], pl->cmds[i].argv);
            perror(pl->cmds[i].argv[0]);
            _exit(127);
        } else {
            pids[i] = pid;
        }
    }

    // Parent: close all pipe fds
    if (pipes) {
        for (int k = 0; k < pipes_needed; ++k) {
            close(pipes[k][0]);
            close(pipes[k][1]);
        }
    }

    if (pl->background) {
        // Background: do not wait; print last pid as job hint
        fprintf(stderr, "[bg] started pid=%d\n", (int)pids[n-1]);
        free(pipes);
        free(pids);
        return 0;
    }

    // Foreground: wait for all
    int status = 0;
    for (int i = 0; i < n; ++i) {
        int st;
        if (waitpid(pids[i], &st, 0) < 0) perror("waitpid");
        status = st; // last status
    }

    free(pipes);
    free(pids);

    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 0;
}

static void print_prompt(void) {
    // Simple prompt: current directory basename + $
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

int main(void) {
    // Install signal handlers
    struct sigaction sa_int, sa_chld;
    memset(&sa_int, 0, sizeof(sa_int));
    sa_int.sa_handler = sigint_handler;
    sigemptyset(&sa_int.sa_mask);
    sa_int.sa_flags = SA_RESTART; // restart interrupted syscalls like read
    sigaction(SIGINT, &sa_int, NULL);

    memset(&sa_chld, 0, sizeof(sa_chld));
    sa_chld.sa_handler = sigchld_handler;
    sigemptyset(&sa_chld.sa_mask);
    sa_chld.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa_chld, NULL);

    char *line = NULL;
    size_t cap = 0;

    while (1) {
        g_interrupted = 0;
        print_prompt();
        ssize_t n = getline(&line, &cap, stdin);
        if (n < 0) {
            if (errno == EINTR) {
                // interrupted by signal; continue loop
                clearerr(stdin);
                continue;
            }
            // EOF (Ctrl-D) or error
            printf("\n");
            break;
        }
        trim_trailing_newline(line);
        // Ignore empty lines
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') continue;

        // Tokenize
        int ntok = 0;
        char **toks = tokenize(line, &ntok);
        if (!toks) { perror("tokenize"); continue; }
        if (ntok == 0) { free_tokens(toks); continue; }

        // Parse
        Pipeline pl = {0};
        if (parse_pipeline(toks, ntok, &pl) != 0) {
            free_tokens(toks);
            free_pipeline(&pl);
            continue;
        }
        free_tokens(toks);

        // Execute
        run_pipeline(&pl);
        free_pipeline(&pl);
    }

    free(line);
    return 0;
}
