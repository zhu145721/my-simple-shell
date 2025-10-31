#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "executor.h"

static int open_redirect_file(const char *path, redirect_mode_t mode, int is_write) {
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
    return fd;
}

int run_pipeline(Pipeline *pl) {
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

            if (i > 0) {
                if (dup2(pipes[i-1][0], STDIN_FILENO) < 0) { perror("dup2 in"); _exit(127); }
            }
            if (i < n-1) {
                if (dup2(pipes[i][1], STDOUT_FILENO) < 0) { perror("dup2 out"); _exit(127); }
            }
            if (pipes) {
                for (int k = 0; k < pipes_needed; ++k) {
                    close(pipes[k][0]);
                    close(pipes[k][1]);
                }
            }

            Command *c = &pl->cmds[i];
            if (c->in_file) {
                int fd = open_redirect_file(c->in_file, R_NONE, 0);
                if (fd < 0) _exit(127);
                if (dup2(fd, STDIN_FILENO) < 0) { perror("dup2 <"); _exit(127); }
                close(fd);
            }
            if (c->out_file) {
                int fd = open_redirect_file(c->out_file, c->out_mode, 1);
                if (fd < 0) _exit(127);
                if (dup2(fd, STDOUT_FILENO) < 0) { perror("dup2 >"); _exit(127); }
                close(fd);
            }
            if (c->err_file) {
                int flags = O_WRONLY | O_CREAT | (c->err_mode == R_APPEND ? O_APPEND : O_TRUNC);
                int fd = open(c->err_file, flags, 0644);
                if (fd < 0) { perror(c->err_file); _exit(127); }
                if (dup2(fd, STDERR_FILENO) < 0) { perror("dup2 2>"); _exit(127); }
                close(fd);
            }

            execvp(pl->cmds[i].argv[0], pl->cmds[i].argv);
            perror(pl->cmds[i].argv[0]);
            _exit(127);
        } else {
            pids[i] = pid;
        }
    }

    if (pipes) {
        for (int k = 0; k < pipes_needed; ++k) {
            close(pipes[k][0]);
            close(pipes[k][1]);
        }
    }

    if (pl->background) {
        fprintf(stderr, "[bg] started pid=%d\n", (int)pids[n-1]);
        free(pipes);
        free(pids);
        return 0;
    }

    int status = 0;
    for (int i = 0; i < n; ++i) {
        int st;
        if (waitpid(pids[i], &st, 0) < 0) perror("waitpid");
        status = st;
    }

    free(pipes);
    free(pids);

    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 0;
}
