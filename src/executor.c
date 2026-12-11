#define _POSIX_C_SOURCE 200809L
#include "voish.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

extern char **environ;

static void exec_path(const char *path, char *const argv[])
{
    execve(path, argv, environ);
    if (errno != ENOEXEC) return;
    size_t argc = 0;
    while (argv[argc]) ++argc;
    char **args = calloc(argc + 2, sizeof(*args));
    if (!args) return;
    args[0] = (char *)"sh";
    args[1] = (char *)path;
    for (size_t i = 1; i < argc; ++i) args[i + 1] = argv[i];
    execve("/bin/sh", args, environ);
    int saved = errno;
    free(args);
    errno = saved;
}

void voish_execvp(const char *command, char *const argv[])
{
    if (strchr(command, '/')) { exec_path(command, argv); return; }
    const char *path = getenv("PATH");
    if (!path) path = "/usr/bin:/bin";
    size_t size = strlen(path) + strlen(command) + 3;
    char *candidate = malloc(size);
    if (!candidate) return;
    int denied = 0, saved = ENOENT;
    for (const char *p = path; ; ) {
        const char *colon = strchr(p, ':');
        size_t n = colon ? (size_t)(colon - p) : strlen(p);
        snprintf(candidate, size, "%.*s%s%s", (int)n, p, n ? "/" : "", command);
        exec_path(candidate, argv);
        saved = errno;
        if (saved == EACCES) denied = 1;
        else if (saved != ENOENT && saved != ENOTDIR) break;
        if (!colon) { saved = denied ? EACCES : ENOENT; break; }
        p = colon + 1;
    }
    free(candidate);
    errno = saved;
}

static int apply_redirections(Command *c)
{
    for (int i = 0; i < c->redir_count; ++i) {
        VoishRedir *r = &c->redirs[i];
        switch (r->type) {
        case TOK_IN: {
            int fd = open(r->target, O_RDONLY);
            if (fd == -1) {
                perror(r->target);
                return -1;
            }
            if (dup2(fd, STDIN_FILENO) == -1) {
                perror("dup2");
                close(fd);
                return -1;
            }
            close(fd);
            break;
        }
        case TOK_HEREDOC:
        case TOK_HEREDOC_LITERAL:
        case TOK_HERESTRING: {
            FILE *tmp = tmpfile();
            if (!tmp) {
                perror("voish: here-string");
                return -1;
            }
            if (r->target && fputs(r->target, tmp) == EOF) {
                fclose(tmp);
                return -1;
            }
            if (r->type == TOK_HERESTRING) fputc('\n', tmp);
            rewind(tmp);
            if (dup2(fileno(tmp), STDIN_FILENO) == -1) {
                perror("dup2");
                fclose(tmp);
                return -1;
            }
            fclose(tmp);
            break;
        }
        case TOK_OUT:
        case TOK_APPEND:
        case TOK_ERR_OUT:
        case TOK_ERR_APPEND:
        case TOK_BOTH_OUT:
        case TOK_BOTH_APPEND: {
            int both = (r->type == TOK_BOTH_OUT || r->type == TOK_BOTH_APPEND);
            int out = (r->type == TOK_ERR_OUT || r->type == TOK_ERR_APPEND)
                      ? STDERR_FILENO : STDOUT_FILENO;
            int append = (r->type == TOK_APPEND || r->type == TOK_ERR_APPEND ||
                          r->type == TOK_BOTH_APPEND);
            int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
            int fd = open(r->target, flags, 0666);
            if (fd == -1) {
                perror(r->target);
                return -1;
            }
            if (dup2(fd, out) == -1) {
                perror("dup2");
                close(fd);
                return -1;
            }
            close(fd);
            if (both && dup2(STDOUT_FILENO, STDERR_FILENO) == -1) {
                perror("dup2");
                return -1;
            }
            break;
        }
        case TOK_ERR_TO_OUT:
            if (dup2(STDOUT_FILENO, STDERR_FILENO) == -1) {
                perror("dup2");
                return -1;
            }
            break;
        case TOK_OUT_TO_ERR:
            if (dup2(STDERR_FILENO, STDOUT_FILENO) == -1) {
                perror("dup2");
                return -1;
            }
            break;
        default:
            break;
        }
    }
    return 0;
}

static void apply_child_env(Command *c)
{
    for (int i = 0; i < c->envc; ++i) {
        char *eq = strchr(c->env[i], '=');
        if (!eq)
            continue;
        *eq = '\0';
        (void)setenv(c->env[i], eq + 1, 1);
        (void)voish_export_var(c->env[i], 1);
        *eq = '=';
    }
}

int execute_stage_command(Command *c)
{
    if (apply_redirections(c) == -1)
        return 1;
    apply_child_env(c);
    if (!c->argc)
        return 0;
    voish_execvp(c->argv[0], c->argv);
    int e = errno;
    perror(c->argv[0]);
    return e == ENOENT ? 127 : 126;
}

static void build_pipeline_label(const Pipeline *pl, char *buf, size_t size)
{
    size_t pos = 0;
    buf[0] = '\0';
    for (int i = 0; i < pl->count && pos + 2 < size; ++i) {
        if (i > 0) {
            int n = snprintf(buf + pos, size - pos, " | ");
            if (n > 0) pos += (size_t)n;
        }
        if (pl->commands[i].stage_tokens) {
            for (int j = 0; j < pl->commands[i].stage_count && pos + 2 < size; ++j) {
                const char *word = pl->commands[i].stage_tokens[j].value;
                if (!word) continue;
                int n = snprintf(buf + pos, size - pos, "%s%s", j ? " " : "", word);
                if (n > 0) pos += (size_t)n;
            }
        }
        for (int j = 0; j < pl->commands[i].argc && pos + 2 < size; ++j) {
            int n = snprintf(buf + pos, size - pos, "%s%s",
                             j > 0 ? " " : "", pl->commands[i].argv[j]);
            if (n > 0) pos += (size_t)n;
        }
    }
    if (pl->background && pos + 3 < size) {
        snprintf(buf + pos, size - pos, " &");
    }
}

static int wait_foreground_pipeline(pid_t pgid, pid_t *pids, int count,
                                    const char *label)
{
    int remaining = count;
    int last_status = 0;
    int stopped = 0;
    int statuses[VOISH_MAX_COMMANDS];
    pid_t last_pid = pids[count - 1];
    for (int k = 0; k < count && k < VOISH_MAX_COMMANDS; ++k)
        statuses[k] = 0;

    while (remaining > 0) {
        int st = 0;
        pid_t w = (pgid > 0) ? waitpid(-pgid, &st, WUNTRACED)
                             : waitpid(-1, &st, WUNTRACED);
        if (w == -1) {
            if (errno == EINTR)
                continue;
            if (errno == ECHILD)
                break;
            perror("waitpid");
            last_status = 1;
            break;
        }

        int idx = -1;
        for (int k = 0; k < count; ++k) {
            if (pids[k] == w) {
                idx = k;
                break;
            }
        }

        if (WIFSTOPPED(st)) {
            if (idx < 0) {
                jobs_update_pid(w, st);
                continue;
            }
            stopped = 1;
            break;
        }

        if (WIFEXITED(st) || WIFSIGNALED(st)) {
            if (idx < 0) {
                jobs_update_pid(w, st);
                continue;
            }
            --remaining;
            pids[idx] = 0;
            int child_status = WIFEXITED(st) ? WEXITSTATUS(st)
                                             : 128 + WTERMSIG(st);
            if (idx < VOISH_MAX_COMMANDS)
                statuses[idx] = child_status;
            if (w == last_pid)
                last_status = child_status;
        }
    }

    if (stopped) {
        pid_t job_pgid = (pgid > 0) ? pgid : pids[0];
        int jid = jobs_add(job_pgid, pids, count, JOB_STOPPED, label);
        if (jid > 0)
            fprintf(stderr, "\n[%d]+  Stopped                 %s\n", jid, label);
        return 128 + SIGTSTP;
    }

    if (voish_opt_pipefail) {
        for (int k = count - 1; k >= 0; --k) {
            if (k < VOISH_MAX_COMMANDS && statuses[k] != 0)
                return statuses[k];
        }
    }
    return last_status;
}

int execute_pipeline(Pipeline *pl, VoishHistory *history)
{
    if (!pl || pl->count <= 0)
        return 0;

    char label[512];
    build_pipeline_label(pl, label, sizeof(label));

    int prev = STDIN_FILENO;
    int fds[2] = {-1, -1};
    pid_t pids[VOISH_MAX_COMMANDS];
    pid_t pgid = 0;
    fflush(NULL);

    for (int i = 0; i < pl->count; ++i) {
        int out = STDOUT_FILENO;
        if (i + 1 < pl->count) {
            if (pipe(fds) == -1) {
                perror("pipe");
                if (prev != STDIN_FILENO)
                    close(prev);
                for (int j = 0; j < i; ++j)
                    kill(pids[j], SIGTERM);
                for (int j = 0; j < i; ++j)
                    (void)waitpid(pids[j], NULL, 0);
                return 1;
            }
            out = fds[1];
        }

        pid_t pid = fork();
        if (pid == -1) {
            perror("fork");
            if (fds[0] != -1) close(fds[0]);
            if (fds[1] != -1) close(fds[1]);
            if (prev != STDIN_FILENO) close(prev);
            for (int j = 0; j < i; ++j) kill(pids[j], SIGTERM);
            for (int j = 0; j < i; ++j) (void)waitpid(pids[j], NULL, 0);
            return 1;
        }

        if (pid == 0) {
            pid_t target_pgid = pgid ? pgid : getpid();
            if (voish_interactive)
                (void)setpgid(0, target_pgid);

            if (voish_interactive && !pl->background && voish_tty_fd >= 0 && !pgid) {
                (void)tcsetpgrp(voish_tty_fd, target_pgid);
            }

            signal(SIGINT, SIG_DFL);
            signal(SIGQUIT, SIG_DFL);
            signal(SIGTSTP, SIG_DFL);
            signal(SIGTTIN, SIG_DFL);
            signal(SIGTTOU, SIG_DFL);
            signal(SIGCHLD, SIG_DFL);
            signal(SIGHUP, SIG_DFL);
            signal(SIGTERM, SIG_DFL);

            if (prev != STDIN_FILENO && dup2(prev, STDIN_FILENO) == -1) _exit(126);
            if (out != STDOUT_FILENO && dup2(out, STDOUT_FILENO) == -1) _exit(126);
            if (prev != STDIN_FILENO) close(prev);
            if (fds[0] != -1) close(fds[0]);
            if (fds[1] != -1) close(fds[1]);

            if (pl->background && i == 0 && !voish_interactive && prev == STDIN_FILENO) {
                int nullfd = open("/dev/null", O_RDONLY);
                if (nullfd >= 0) { (void)dup2(nullfd, 0); if (nullfd != 0) close(nullfd); }
            }

            if (pl->commands[i].stage_tokens) {
                int st = shell_execute_stage(pl->commands[i].stage_tokens,
                                              pl->commands[i].stage_count, history);
                fflush(NULL);
                _exit(st & 255);
            }

            if (apply_redirections(&pl->commands[i]) == -1)
                _exit(1);

            apply_child_env(&pl->commands[i]);

            if (pl->commands[i].argc == 0)
                _exit(0);

            if (builtin_is_builtin(pl->commands[i].argv[0])) {
                int dummy_exit = 0;
                int handled = 0;
                int st = builtin_run(pl->commands[i].argc,
                                     pl->commands[i].argv,
                                     history, &dummy_exit, &handled);
                fflush(stdout);
                fflush(stderr);
                _exit(st);
            }

            voish_execvp(pl->commands[i].argv[0], pl->commands[i].argv);
            int exec_errno = errno;
            perror(pl->commands[i].argv[0]);
            _exit(exec_errno == ENOENT ? 127 : 126);
        }

        if (!pgid)
            pgid = pid;
        if (voish_interactive)
            (void)setpgid(pid, pgid);
        pids[i] = pid;

        if (i == 0 && voish_interactive && !pl->background && voish_tty_fd >= 0) {
            (void)tcsetpgrp(voish_tty_fd, pgid);
        }

        if (prev != STDIN_FILENO)
            close(prev);
        if (i + 1 < pl->count) {
            close(fds[1]);
            prev = fds[0];
            fds[0] = fds[1] = -1;
        }
    }

    if (pl->background) {
        voish_last_bg_pid = pids[pl->count - 1];
        int jid = jobs_add(pgid, pids, pl->count, JOB_RUNNING, label);
        if (voish_interactive && jid > 0)
            fprintf(stderr, "[%d] %ld\n", jid, (long)pids[pl->count - 1]);
        return 0;
    }

    int result = wait_foreground_pipeline(voish_interactive ? pgid : 0, pids, pl->count, label);

    if (voish_interactive && voish_tty_fd >= 0) {
        (void)tcsetpgrp(voish_tty_fd, voish_shell_pgid ? voish_shell_pgid : getpgrp());
    }
    return result;
}
