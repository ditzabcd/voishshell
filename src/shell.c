#define _POSIX_C_SOURCE 200809L
#include "voish.h"

#include <errno.h>
#include <ctype.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <pwd.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static int voish_cond_depth = 0;
static int stage_child = 0;

static char cached_user[128] = "user";
static char cached_host[256] = "localhost";
static char custom_prompt_fmt[512] = "";

void shell_init_cache(void)
{
    const char *u = getenv("USER");
    if (!u || !*u) {
        struct passwd *pw = getpwuid(getuid());
        if (pw && pw->pw_name)
            u = pw->pw_name;
    }
    if (u && *u)
        snprintf(cached_user, sizeof(cached_user), "%s", u);

    if (gethostname(cached_host, sizeof(cached_host) - 1) == -1)
        strcpy(cached_host, "localhost");
    cached_host[sizeof(cached_host) - 1] = '\0';
}

int voish_pwd_is_valid(const char *pwd)
{
    struct stat a, b;
    if (!pwd || pwd[0] != '/')
        return 0;
    if (stat(pwd, &a) == -1 || stat(".", &b) == -1)
        return 0;
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

void shell_set_prompt_format(const char *fmt)
{
    if (!fmt) {
        custom_prompt_fmt[0] = '\0';
        return;
    }
    snprintf(custom_prompt_fmt, sizeof(custom_prompt_fmt), "%s", fmt);
}

void shell_prompt(char *buffer, size_t size)
{
    if (!size)
        return;

    const char *user = getenv("USER");
    if (!user || !*user)
        user = cached_user;

    char cwd[4096] = "?";
    const char *pwd = getenv("PWD");
    if (pwd && voish_pwd_is_valid(pwd)) {
        snprintf(cwd, sizeof(cwd), "%s", pwd);
    } else if (!getcwd(cwd, sizeof(cwd))) {
        strcpy(cwd, "?");
    }

    const char *home = getenv("HOME");
    char display[4096];
    if (home && *home && !strncmp(cwd, home, strlen(home)) &&
        (cwd[strlen(home)] == '/' || cwd[strlen(home)] == '\0')) {
        snprintf(display, sizeof(display), "~%s", cwd + strlen(home));
    } else {
        snprintf(display, sizeof(display), "%s", cwd);
    }

    if (custom_prompt_fmt[0] != '\0') {
        size_t out = 0;
        for (const char *p = custom_prompt_fmt; *p && out + 1 < size; ++p) {
            if (*p == '\\' && p[1]) {
                ++p;
                const char *ins = NULL;
                char tmp[32];
                if (*p == 'u') ins = user;
                else if (*p == 'h') ins = cached_host;
                else if (*p == 'w') ins = display;
                else if (*p == '?') {
                    snprintf(tmp, sizeof(tmp), "%d", voish_last_status);
                    ins = tmp;
                } else if (*p == '$') {
                    ins = (geteuid() == 0) ? "#" : "$";
                } else if (*p == 'e') {
                    buffer[out++] = '\033';
                    continue;
                } else {
                    buffer[out++] = *p;
                    continue;
                }
                if (ins) {
                    size_t ilen = strlen(ins);
                    if (out + ilen >= size) ilen = size - out - 1;
                    memcpy(buffer + out, ins, ilen);
                    out += ilen;
                }
            } else {
                buffer[out++] = *p;
            }
        }
        buffer[out] = '\0';
        return;
    }

    char prompt_char = (geteuid() == 0) ? '#' : '$';
    snprintf(buffer, size, "\033[37m[%s@%s %s]%c \033[0m",
             user, cached_host, display, prompt_char);
}

static int save_parent_fd(int fd, int saved[3])
{
    if (saved[fd] == -1) {
        saved[fd] = fcntl(fd, F_DUPFD_CLOEXEC, 3);
        if (saved[fd] == -1) {
            perror("dup");
            return -1;
        }
    }
    return 0;
}

static int apply_parent_redirections(Command *c, int saved[3])
{
    fflush(NULL);
    saved[0] = saved[1] = saved[2] = -1;

    for (int i = 0; i < c->redir_count; ++i) {
        VoishRedir *r = &c->redirs[i];
        switch (r->type) {
        case TOK_IN: {
            if (save_parent_fd(STDIN_FILENO, saved) == -1)
                return -1;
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
            if (save_parent_fd(STDIN_FILENO, saved) == -1)
                return -1;
            FILE *tmp = tmpfile();
            if (!tmp) {
                perror("voish: here-string");
                return -1;
            }
            if (r->target)
                fputs(r->target, tmp);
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
            if (save_parent_fd(out, saved) == -1)
                return -1;
            if (both && save_parent_fd(STDERR_FILENO, saved) == -1)
                return -1;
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
            if (save_parent_fd(STDERR_FILENO, saved) == -1)
                return -1;
            if (dup2(STDOUT_FILENO, STDERR_FILENO) == -1) {
                perror("dup2");
                return -1;
            }
            break;
        case TOK_OUT_TO_ERR:
            if (save_parent_fd(STDOUT_FILENO, saved) == -1)
                return -1;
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

static void restore_parent_redirections(int saved[3])
{
    fflush(stdout);
    fflush(stderr);
    for (int i = 0; i < 3; ++i) {
        if (saved[i] != -1) {
            (void)dup2(saved[i], i);
            close(saved[i]);
            saved[i] = -1;
        }
    }
}

static void free_command_redirs(Command *cmd)
{
    for (int i = 0; i < cmd->redir_count; ++i) {
        free(cmd->redirs[i].target);
        cmd->redirs[i].target = NULL;
    }
    cmd->redir_count = 0;
}

/* Consume redirections without expanding their targets (dry-run). */
static int skip_redirections(TokenList *list, int *pos)
{
    while (*pos < list->count && is_redir_token(list->items[*pos].type)) {
        TokenType op = list->items[*pos].type;
        ++*pos;
        if (op == TOK_ERR_TO_OUT || op == TOK_OUT_TO_ERR)
            continue;
        if (*pos >= list->count || list->items[*pos].type != TOK_WORD)
            return -1;
        ++*pos;
    }
    return 0;
}

/* Parse redirections that follow a compound command. Returns -1 on error,
 * 0 when none were applied, and 1 when they were applied and must be restored. */
static int parse_compound_redirs(TokenList *list, int *pos, Command *cmd,
                                 int apply, int saved[3])
{
    memset(cmd, 0, sizeof(*cmd));
    saved[0] = saved[1] = saved[2] = -1;

    int rc = apply ? parse_redirections(list->items, list->count, pos, cmd)
                   : skip_redirections(list, pos);
    if (rc == -1) {
        free_command_redirs(cmd);
        fprintf(stderr, "voish: syntax error: invalid redirection\n");
        return -1;
    }
    if (!apply || cmd->redir_count == 0)
        return 0;

    fflush(stdout);
    fflush(stderr);
    if (apply_parent_redirections(cmd, saved) == -1) {
        voish_runtime_error = 1;
        restore_parent_redirections(saved);
        free_command_redirs(cmd);
        return -1;
    }
    return 1;
}

static int expand_alias_in_tokens(TokenList *list, int pos)
{
    char visited[16][256];
    int vcount = 0;

    while (pos < list->count &&
           list->items[pos].type == TOK_WORD &&
           !list->items[pos].quoted &&
           list->items[pos].value) {
        const char *name = list->items[pos].value;
        int seen = 0;
        for (int i = 0; i < vcount; ++i) {
            if (!strcmp(visited[i], name)) {
                seen = 1;
                break;
            }
        }
        if (seen || vcount >= 16)
            break;

        const char *expansion = alias_lookup(name);
        if (!expansion)
            break;

        snprintf(visited[vcount++], sizeof(visited[0]), "%s", name);

        TokenList sub;
        int sub_n = tokenize_line(expansion, &sub);
        if (sub_n <= 0) {
            free_token_list(&sub);
            break;
        }

        if (token_list_splice(list, pos, &sub) == -1) {
            free_token_list(&sub);
            return -1;
        }
        free(sub.items);
    }
    return 0;
}

static int apply_env_pairs(char **env_pairs, int envc)
{
    for (int i = 0; i < envc; ++i) {
        char *eq = strchr(env_pairs[i], '=');
        if (!eq)
            continue;
        *eq = '\0';
        int rc = setenv(env_pairs[i], eq + 1, 1);
        *eq = '=';
        if (rc == -1) {
            perror("setenv");
            return -1;
        }
    }
    return 0;
}

static void save_and_apply_temp_env(char **env_pairs, int envc, char ***saved_out)
{
    *saved_out = NULL;
    if (envc <= 0)
        return;

    char **saved = calloc((size_t)envc, sizeof(char *));
    if (!saved)
        return;

    for (int i = 0; i < envc; ++i) {
        char *eq = strchr(env_pairs[i], '=');
        if (!eq)
            continue;
        *eq = '\0';
        const char *old = getenv(env_pairs[i]);
        saved[i] = malloc((old ? strlen(old) : 0) + 3);
        if (!saved[i]) { *eq = '='; continue; }
        saved[i][0] = old ? '1' : '0';
        saved[i][1] = voish_var_exported(env_pairs[i]) ? '1' : '0';
        strcpy(saved[i] + 2, old ? old : "");
        (void)setenv(env_pairs[i], eq + 1, 1);
        (void)voish_export_var(env_pairs[i], 1);
        *eq = '=';
    }
    *saved_out = saved;
}

static void restore_temp_env(char **env_pairs, int envc, char **saved)
{
    if (!saved)
        return;
    for (int i = envc - 1; i >= 0; --i) {
        char *eq = strchr(env_pairs[i], '=');
        if (eq) {
            *eq = '\0';
            if (!saved[i]) { *eq = '='; continue; }
            if (saved[i][0] == '1')
                (void)setenv(env_pairs[i], saved[i] + 2, 1);
            else
                (void)unsetenv(env_pairs[i]);
            (void)voish_export_var(env_pairs[i], saved[i][1] == '1');
            *eq = '=';
        }
        free(saved[i]);
    }
    free(saved);
}

static void xtrace_pipeline(const Pipeline *pl)
{
    if (!voish_opt_xtrace)
        return;
    for (int i = 0; i < pl->count; ++i) {
        fputs("+", stderr);
        for (int j = 0; j < pl->commands[i].argc; ++j)
            fprintf(stderr, " %s", pl->commands[i].argv[j]);
        fputc('\n', stderr);
    }
}

static int run_one(Pipeline *pl, VoishHistory *h, int *should_exit)
{
    int may_exec = stage_child;
    stage_child = 0;
    xtrace_pipeline(pl);
    if (pl->count == 1 && !pl->background &&
        pl->commands[0].argc == 0 && pl->commands[0].envc > 0) {
        int saved[3] = {-1, -1, -1};
        if (apply_parent_redirections(&pl->commands[0], saved) == -1) {
            restore_parent_redirections(saved);
            return 1;
        }
        restore_parent_redirections(saved);
        if (apply_env_pairs(pl->commands[0].env, pl->commands[0].envc) != 0)
            return 1;
        /* Pure assignments take the status of their last command substitution. */
        return voish_cmdsub_status >= 0 ? voish_cmdsub_status : 0;
    }

    if (pl->count == 1 && !pl->background &&
        pl->commands[0].argc == 0 && pl->commands[0].envc == 0) {
        int saved[3] = {-1, -1, -1};
        if (apply_parent_redirections(&pl->commands[0], saved) == -1) {
            restore_parent_redirections(saved);
            return 1;
        }
        restore_parent_redirections(saved);
        return 0;
    }

    if (pl->count == 1 && !pl->background &&
        pl->commands[0].argc > 0 &&
        shell_has_function(pl->commands[0].argv[0])) {
        int saved[3] = {-1, -1, -1};
        if (apply_parent_redirections(&pl->commands[0], saved) == -1) {
            restore_parent_redirections(saved);
            return 1;
        }
        char **saved_env = NULL;
        save_and_apply_temp_env(pl->commands[0].env, pl->commands[0].envc, &saved_env);
        int fstatus = 0;
        int rc = shell_invoke_function(pl->commands[0].argv[0],
                                       pl->commands[0].argc,
                                       pl->commands[0].argv,
                                       h, should_exit, &fstatus);
        restore_temp_env(pl->commands[0].env, pl->commands[0].envc, saved_env);
        restore_parent_redirections(saved);
        return rc == 0 ? fstatus : 1;
    }

    if (pl->count == 1 && !pl->background &&
        pl->commands[0].argc > 0 &&
        builtin_is_builtin(pl->commands[0].argv[0])) {
        int saved[3] = {-1, -1, -1};
        if (apply_parent_redirections(&pl->commands[0], saved) == -1) {
            restore_parent_redirections(saved);
            return 1;
        }
        char **saved_env = NULL;
        save_and_apply_temp_env(pl->commands[0].env, pl->commands[0].envc, &saved_env);

        int handled = 0;
        int status = builtin_run(pl->commands[0].argc,
                                 pl->commands[0].argv,
                                 h, should_exit, &handled);

        restore_temp_env(pl->commands[0].env, pl->commands[0].envc, saved_env);
        if (!strcmp(pl->commands[0].argv[0], "exec") && pl->commands[0].argc == 1 && status == 0) {
            for (int fd = 0; fd < 3; ++fd) if (saved[fd] >= 0) close(saved[fd]);
        } else restore_parent_redirections(saved);
        if (handled)
            return status;
    }
    if (may_exec && pl->count == 1 && !pl->background)
        return execute_stage_command(&pl->commands[0]);
    return execute_pipeline(pl, h);
}

static int tok_is_word(const Token *t, const char *kw)
{
    return t->type == TOK_WORD && !t->quoted && t->value && !strcmp(t->value, kw);
}

static int is_terminator_tok(const Token *t)
{
    return t->type == TOK_SEMI || t->type == TOK_NEWLINE ||
           t->type == TOK_AND || t->type == TOK_OR ||
           t->type == TOK_BACKGROUND || t->type == TOK_RPAREN ||
           t->type == TOK_DSEMI || t->type == TOK_DSEMI_AMP || t->type == TOK_SEMI_AMP;
}

static int is_stop_keyword(const Token *t, const char *const *stops)
{
    if (!stops || t->type != TOK_WORD || t->quoted || !t->value)
        return 0;
    for (int i = 0; stops[i]; ++i) {
        if (!strcmp(t->value, stops[i]))
            return 1;
    }
    return 0;
}

static void skip_newlines(const TokenList *list, int *pos)
{
    while (*pos < list->count && list->items[*pos].type == TOK_NEWLINE)
        ++(*pos);
}

/* Forward declarations for recursive-descent compound/list execution */
static int eval_list(TokenList *list, int *pos, const char *const *stop_kws,
                     int stop_rparen, int execute, VoishHistory *h,
                     int *should_exit, int *out_status);

static int skip_simple_unit(TokenList *list, int *pos)
{
    if (*pos >= list->count)
        return -1;

    if (tok_is_word(&list->items[*pos], "if")) {
        int dummy = 0;
        int exit_flag = 0;
        /* Use eval_list's if-handler in dry-run (execute=0) mode */
        const char *stops[] = {"fi", NULL};
        ++(*pos);
        /* Skip condition up to 'then' */
        const char *then_stop[] = {"then", NULL};
        if (eval_list(list, pos, then_stop, 0, 0, NULL, &exit_flag, &dummy) != 0)
            return -1;
        if (*pos >= list->count || !tok_is_word(&list->items[*pos], "then"))
            return -1;
        ++(*pos);

        for (;;) {
            const char *branch_stops[] = {"elif", "else", "fi", NULL};
            if (eval_list(list, pos, branch_stops, 0, 0, NULL, &exit_flag, &dummy) != 0)
                return -1;
            if (*pos >= list->count)
                return -1;
            if (tok_is_word(&list->items[*pos], "elif")) {
                ++(*pos);
                if (eval_list(list, pos, then_stop, 0, 0, NULL, &exit_flag, &dummy) != 0)
                    return -1;
                if (*pos >= list->count || !tok_is_word(&list->items[*pos], "then"))
                    return -1;
                ++(*pos);
            } else if (tok_is_word(&list->items[*pos], "else")) {
                ++(*pos);
                if (eval_list(list, pos, stops, 0, 0, NULL, &exit_flag, &dummy) != 0)
                    return -1;
                if (*pos >= list->count || !tok_is_word(&list->items[*pos], "fi"))
                    return -1;
                ++(*pos);
                break;
            } else if (tok_is_word(&list->items[*pos], "fi")) {
                ++(*pos);
                break;
            } else {
                return -1;
            }
        }
        return 0;
    }

    if (tok_is_word(&list->items[*pos], "{")) {
        int dummy = 0, exit_flag = 0;
        const char *brace_stop[] = {"}", NULL};
        ++(*pos);
        if (eval_list(list, pos, brace_stop, 0, 0, NULL, &exit_flag, &dummy) != 0)
            return -1;
        if (*pos >= list->count || !tok_is_word(&list->items[*pos], "}"))
            return -1;
        ++(*pos);
        return 0;
    }

    if (list->items[*pos].type == TOK_LPAREN) {
        int dummy = 0, exit_flag = 0;
        ++(*pos);
        if (eval_list(list, pos, NULL, 1, 0, NULL, &exit_flag, &dummy) != 0)
            return -1;
        if (*pos >= list->count || list->items[*pos].type != TOK_RPAREN)
            return -1;
        ++(*pos);
        return 0;
    }

    int saw = 0;
    while (*pos < list->count && !is_terminator_tok(&list->items[*pos])) {
        if (list->items[*pos].type == TOK_PIPE) {
            break;
        }
        if (is_redir_token(list->items[*pos].type)) {
            if (skip_redirections(list, pos) != 0) return -1;
            saw = 1;
            continue;
        }
        if (list->items[*pos].type != TOK_WORD) return -1;
        saw = 1;
        ++(*pos);
    }
    return saw ? 0 : -1;
}

static int eval_if_statement(TokenList *list, int *pos, int execute,
                             VoishHistory *h, int *should_exit, int *out_status)
{
    const char *then_stop[] = {"then", NULL};
    const char *branch_stops[] = {"elif", "else", "fi", NULL};
    const char *fi_stop[] = {"fi", NULL};

    ++(*pos); /* consume 'if' */

    int branch_taken = 0;
    int final_status = 0;

    for (;;) {
        int cond_status = 1;
        int run_cond = execute && !branch_taken;

        int erc;
        if (run_cond)
            ++voish_cond_depth;
        erc = eval_list(list, pos, then_stop, 0, run_cond, h, should_exit, &cond_status);
        if (run_cond)
            --voish_cond_depth;
        if (erc != 0)
            return -1;
        if (*should_exit) {
            *out_status = voish_last_status;
            return 0;
        }
        if (*pos >= list->count || !tok_is_word(&list->items[*pos], "then")) {
            fprintf(stderr, "voish: syntax error: expected 'then'\n");
            return -1;
        }
        ++(*pos); /* consume 'then' */

        int run_body = run_cond && (cond_status == 0);
        if (run_body)
            branch_taken = 1;

        int body_status = 0;
        if (eval_list(list, pos, branch_stops, 0, run_body, h, should_exit, &body_status) != 0)
            return -1;
        if (run_body)
            final_status = body_status;
        if (*should_exit) {
            *out_status = voish_last_status;
            return 0;
        }

        if (*pos >= list->count) {
            fprintf(stderr, "voish: syntax error: expected 'fi'\n");
            return -1;
        }

        if (tok_is_word(&list->items[*pos], "elif")) {
            ++(*pos);
            continue;
        }

        if (tok_is_word(&list->items[*pos], "else")) {
            ++(*pos);
            int run_else = execute && !branch_taken;
            int else_status = 0;
            if (eval_list(list, pos, fi_stop, 0, run_else, h, should_exit, &else_status) != 0)
                return -1;
            if (run_else)
                final_status = else_status;
            if (*should_exit) {
                *out_status = voish_last_status;
                return 0;
            }
        }

        if (*pos >= list->count || !tok_is_word(&list->items[*pos], "fi")) {
            fprintf(stderr, "voish: syntax error: expected 'fi'\n");
            return -1;
        }
        ++(*pos); /* consume 'fi' */
        break;
    }

    *out_status = final_status;
    if (execute)
        voish_last_status = final_status;
    return 0;
}

static int eval_subshell(TokenList *list, int *pos, int execute,
                         VoishHistory *h, int *should_exit, int *out_status)
{
    ++(*pos); /* consume '(' */
    if (!execute) {
        int dummy = 0;
        if (eval_list(list, pos, NULL, 1, 0, h, should_exit, &dummy) != 0)
            return -1;
        if (*pos >= list->count || list->items[*pos].type != TOK_RPAREN) {
            fprintf(stderr, "voish: syntax error: expected ')'\n");
            return -1;
        }
        ++(*pos);
        Command redir_cmd;
        int saved[3];
        if (parse_compound_redirs(list, pos, &redir_cmd, 0, saved) == -1)
            return -1;
        free_command_redirs(&redir_cmd);
        *out_status = 0;
        return 0;
    }

    /* Validate closing ')' first in dry-run to find token span */
    int scan_pos = *pos;
    int dummy = 0, dummy_exit = 0;
    if (eval_list(list, &scan_pos, NULL, 1, 0, NULL, &dummy_exit, &dummy) != 0 ||
        scan_pos >= list->count || list->items[scan_pos].type != TOK_RPAREN) {
        fprintf(stderr, "voish: syntax error: expected ')'\n");
        return -1;
    }

    int after = scan_pos + 1;
    Command redir_cmd;
    int saved[3];
    int applied = parse_compound_redirs(list, &after, &redir_cmd, 1, saved);
    if (applied < 0 && voish_runtime_error) {
        *pos = after; *out_status = voish_last_status = 1; return 0;
    }
    if (applied < 0)
        return -1;

    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid == -1) {
        if (applied)
            restore_parent_redirections(saved);
        free_command_redirs(&redir_cmd);
        perror("fork");
        return -1;
    }
    if (pid == 0) {
        voish_interactive = 0;
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        int sub_st = 0;
        int sub_exit = 0;
        int rc = eval_list(list, pos, NULL, 1, 1, h, &sub_exit, &sub_st);
        fflush(stdout);
        fflush(stderr);
        _exit(rc == 0 ? sub_st : 2);
    }

    *pos = after; /* advance past ')' and its redirections in parent */
    int wst = 0;
    while (waitpid(pid, &wst, 0) == -1) {
        if (errno != EINTR)
            break;
    }
    if (applied)
        restore_parent_redirections(saved);
    free_command_redirs(&redir_cmd);
    int st = WIFEXITED(wst) ? WEXITSTATUS(wst) :
             (WIFSIGNALED(wst) ? 128 + WTERMSIG(wst) : 1);
    *out_status = st;
    voish_last_status = st;
    return 0;
}

/* ---- functions, loops and case ---- */

typedef struct {
    char *name;
    TokenList body;
} VoishFunc;

static VoishFunc functions[VOISH_MAX_FUNCTIONS];
static int function_count = 0;

static VoishFunc *func_find(const char *name)
{
    for (int i = 0; i < function_count; ++i) {
        if (!strcmp(functions[i].name, name))
            return &functions[i];
    }
    return NULL;
}

int shell_has_function(const char *name)
{
    return name && func_find(name) != NULL;
}

static int token_copy_range(const Token *src, int count, TokenList *out)
{
    memset(out, 0, sizeof(*out));
    if (count <= 0)
        return 0;
    out->items = calloc((size_t)count, sizeof(Token));
    if (!out->items)
        return -1;
    out->capacity = count;
    for (int i = 0; i < count; ++i) {
        out->items[i].type = src[i].type;
        out->items[i].quoted = src[i].quoted;
        out->items[i].value = src[i].value ? strdup(src[i].value) : NULL;
        if (src[i].value && !out->items[i].value) {
            free_token_list(out);
            return -1;
        }
        out->count++;
    }
    return 0;
}

int shell_define_function(const char *name, const Token *tokens, int count)
{
    if (!name || !*name)
        return -1;
    VoishFunc *f = func_find(name);
    if (!f) {
        if (function_count >= VOISH_MAX_FUNCTIONS)
            return -1;
        f = &functions[function_count++];
        f->name = strdup(name);
        if (!f->name)
            return -1;
        memset(&f->body, 0, sizeof(f->body));
    } else {
        free_token_list(&f->body);
    }
    return token_copy_range(tokens, count, &f->body);
}

int shell_undef_function(const char *name)
{
    if (!name)
        return -1;
    for (int i = 0; i < function_count; ++i) {
        if (!strcmp(functions[i].name, name)) {
            free(functions[i].name);
            free_token_list(&functions[i].body);
            memmove(&functions[i], &functions[i + 1],
                    (size_t)(function_count - i - 1) * sizeof(*functions));
            --function_count;
            return 0;
        }
    }
    return -1;
}

void shell_functions_destroy(void)
{
    for (int i = 0; i < function_count; ++i) {
        free(functions[i].name);
        free_token_list(&functions[i].body);
    }
    function_count = 0;
}

int shell_invoke_function(const char *name, int argc, char **argv,
                          VoishHistory *history, int *should_exit, int *out_status)
{
    VoishFunc *f = func_find(name);
    if (!f)
        return -1;

    if (voish_func_depth >= VOISH_MAX_CALL_DEPTH) {
        fprintf(stderr, "voish: maximum function call depth exceeded\n");
        *out_status = 1;
        return 0;
    }
    TokenList body;
    if (token_copy_range(f->body.items, f->body.count, &body) != 0) {
        *out_status = 1;
        return 0;
    }

    int saved_argc = voish_script_argc;
    char **saved_argv = voish_script_argv;
    int saved_owned = voish_script_argv_owned;
    int saved_returning = voish_returning;
    int saved_return_status = voish_return_status;

    char **na = calloc((size_t)(argc > 0 ? argc : 1), sizeof(char *));
    if (!na) {
        free_token_list(&body);
        *out_status = 1;
        return 0;
    }
    na[0] = saved_argv && saved_argc > 0 ? saved_argv[0] : (char *)"voish";
    for (int i = 1; i < argc; ++i)
        na[i] = argv[i];
    voish_script_argc = argc;
    voish_script_argv = na;
    voish_script_argv_owned = 0;
    voish_returning = 0;

    voish_func_depth++;
    voish_local_scope_push();
    int pos = 0;
    int status = 0;
    if (eval_list(&body, &pos, NULL, 0, 1, history, should_exit, &status) != 0
        && !voish_returning) {
        status = 2;
    }
    voish_local_scope_pop();
    voish_func_depth--;

    if (voish_returning) {
        status = voish_return_status;
        voish_returning = saved_returning;
        voish_return_status = saved_return_status;
    }
    voish_loop_break = 0;
    voish_loop_continue = 0;

    if (voish_script_argv_owned && voish_script_argv != na)
        voish_free_positional_params();
    voish_script_argc = saved_argc;
    voish_script_argv = saved_argv;
    voish_script_argv_owned = saved_owned;
    free(na);
    free_token_list(&body);

    *out_status = status;
    return 0;
}

/* Add an expanded word to a dynamic string array. */
static int list_add(char ***arr, int *count, int *cap, char *s)
{
    if (*count >= *cap) {
        int nc = *cap ? *cap * 2 : 16;
        char **p = realloc(*arr, (size_t)nc * sizeof(char *));
        if (!p) {
            free(s);
            return -1;
        }
        *arr = p;
        *cap = nc;
    }
    (*arr)[(*count)++] = s;
    return 0;
}

static void list_free(char **arr, int count)
{
    for (int i = 0; i < count; ++i)
        free(arr[i]);
    free(arr);
}

static int expand_token_to_list(const TokenList *list, int idx,
                                char ***arr, int *count, int *cap)
{
    const char *raw = list->items[idx].value;
    if (!raw)
        return 0;

    /* "$@" and $@ expand to the positional parameters as separate words. */
    if (!strcmp(raw, "\"$@\"") || !strcmp(raw, "$@")) {
        for (int i = 1; i < voish_script_argc; ++i) {
            char *copy = strdup(voish_script_argv[i] ? voish_script_argv[i] : "");
            if (!copy || list_add(arr, count, cap, copy) == -1)
                return -1;
        }
        return 0;
    }

    char *words[VOISH_MAX_ARGS];
    int wc = 0;
    if (expand_word_list(raw, words, &wc, VOISH_MAX_ARGS, 0) == -1)
        return -1;
    for (int i = 0; i < wc; ++i) {
        if (list_add(arr, count, cap, words[i]) == -1) {
            for (int j = i; j < wc; ++j)
                free(words[j]);
            return -1;
        }
    }
    return 0;
}

static int eval_for_statement(TokenList *list, int *pos, int execute,
                              VoishHistory *h, int *should_exit, int *out_status)
{
    ++(*pos); /* for */

    if (*pos >= list->count || list->items[*pos].type != TOK_WORD ||
        !list->items[*pos].value) {
        fprintf(stderr, "voish: syntax error: expected loop variable\n");
        return -1;
    }
    char *varname = strdup(list->items[*pos].value);
    if (!varname)
        return -1;
    ++(*pos);
    skip_newlines(list, pos);

    char **items = NULL;
    int icount = 0, icap = 0;

    if (*pos < list->count && tok_is_word(&list->items[*pos], "in")) {
        ++(*pos);
        while (*pos < list->count) {
            Token *t = &list->items[*pos];
            if (t->type == TOK_SEMI || t->type == TOK_NEWLINE ||
                tok_is_word(t, "do"))
                break;
            if (t->type != TOK_WORD) {
                fprintf(stderr, "voish: syntax error in for list\n");
                free(varname);
                list_free(items, icount);
                return -1;
            }
            if (execute &&
                expand_token_to_list(list, *pos, &items, &icount, &icap) == -1) {
                free(varname);
                list_free(items, icount);
                return -1;
            }
            ++(*pos);
        }
    } else {
        for (int i = 1; i < voish_script_argc; ++i) {
            char *copy = strdup(voish_script_argv[i]);
            if (!copy || list_add(&items, &icount, &icap, copy) == -1) {
                free(varname);
                list_free(items, icount);
                return -1;
            }
        }
    }

    while (*pos < list->count &&
           (list->items[*pos].type == TOK_SEMI ||
            list->items[*pos].type == TOK_NEWLINE))
        ++(*pos);
    skip_newlines(list, pos);

    if (*pos >= list->count || !tok_is_word(&list->items[*pos], "do")) {
        fprintf(stderr, "voish: syntax error: expected 'do'\n");
        free(varname);
        list_free(items, icount);
        return -1;
    }
    ++(*pos);

    int body_start = *pos;
    int scan = body_start;
    int dummy_exit = 0, dummy_status = 0;
    const char *done_stop[] = {"done", NULL};
    if (eval_list(list, &scan, done_stop, 0, 0, NULL, &dummy_exit, &dummy_status) != 0) {
        free(varname);
        list_free(items, icount);
        return -1;
    }
    if (scan >= list->count || !tok_is_word(&list->items[scan], "done")) {
        fprintf(stderr, "voish: syntax error: expected 'done'\n");
        free(varname);
        list_free(items, icount);
        return -1;
    }

    int status = 0;
    if (execute) {
        ++voish_loop_depth;
        for (int i = 0; i < icount; ++i) {
            setenv(varname, items[i], 1);
            int p = body_start;
            int st = 0;
            if (eval_list(list, &p, done_stop, 0, 1, h, should_exit, &st) != 0)
                break;
            status = st;
            if (*should_exit || voish_returning)
                break;
            if (voish_loop_break) { --voish_loop_break; break; }
            if (voish_loop_continue) { if (--voish_loop_continue) break; continue; }
            if (voish_interrupted) { voish_interrupted = 0; break; }
        }
        --voish_loop_depth;
        voish_last_status = status;
    }

    *pos = scan + 1;
    *out_status = status;
    free(varname);
    list_free(items, icount);
    return 0;
}

static int eval_while_statement(TokenList *list, int *pos, int execute,
                                VoishHistory *h, int *should_exit, int *out_status,
                                int until)
{
    ++(*pos); /* while / until */
    int cond_start = *pos;
    int scan = cond_start;
    int dummy_exit = 0, dummy_status = 0;
    const char *do_stop[] = {"do", NULL};
    if (eval_list(list, &scan, do_stop, 0, 0, NULL, &dummy_exit, &dummy_status) != 0)
        return -1;
    if (scan >= list->count || !tok_is_word(&list->items[scan], "do")) {
        fprintf(stderr, "voish: syntax error: expected 'do'\n");
        return -1;
    }
    int body_start = scan + 1;
    int scan2 = body_start;
    const char *done_stop[] = {"done", NULL};
    if (eval_list(list, &scan2, done_stop, 0, 0, NULL, &dummy_exit, &dummy_status) != 0)
        return -1;
    if (scan2 >= list->count || !tok_is_word(&list->items[scan2], "done")) {
        fprintf(stderr, "voish: syntax error: expected 'done'\n");
        return -1;
    }

    int status = 0;
    if (execute) {
        ++voish_loop_depth;
        for (;;) {
            int p = cond_start;
            int cst = 0;
            ++voish_cond_depth;
            int crc = eval_list(list, &p, do_stop, 0, 1, h, should_exit, &cst);
            --voish_cond_depth;
            if (crc != 0)
                break;
            if (*should_exit || voish_returning || voish_interrupted)
                break;
            if (until ? (cst != 0) : (cst == 0))
                ;
            else
                break;

            int b = body_start;
            int st = 0;
            if (eval_list(list, &b, done_stop, 0, 1, h, should_exit, &st) != 0)
                break;
            status = st;
            if (*should_exit || voish_returning)
                break;
            if (voish_loop_break) { --voish_loop_break; break; }
            if (voish_loop_continue) { if (--voish_loop_continue) break; continue; }
            if (voish_interrupted) { voish_interrupted = 0; break; }
        }
        --voish_loop_depth;
        voish_last_status = status;
    }

    *pos = scan2 + 1;
    *out_status = status;
    return 0;
}

static int pattern_matches(const char *pat, const char *value)
{
    return fnmatch(pat, value, 0) == 0;
}

static int eval_case_statement(TokenList *list, int *pos, int execute,
                               VoishHistory *h, int *should_exit, int *out_status)
{
    ++(*pos); /* case */
    if (*pos >= list->count || list->items[*pos].type != TOK_WORD) {
        fprintf(stderr, "voish: syntax error: expected case word\n");
        return -1;
    }

    char *subject = NULL;
    char *words[2];
    int wc = 0;
    if (!execute) {
        subject = strdup(list->items[*pos].value ? list->items[*pos].value : "");
        if (!subject)
            return -1;
    } else if (expand_word_list(list->items[*pos].value, words, &wc, 2, 1) == -1 ||
               wc != 1) {
        for (int i = 0; i < wc; ++i) free(words[i]);
        return -1;
    }
    if (execute)
        subject = words[0];
    ++(*pos);
    skip_newlines(list, pos);

    if (*pos >= list->count || !tok_is_word(&list->items[*pos], "in")) {
        fprintf(stderr, "voish: syntax error: expected 'in'\n");
        free(subject);
        return -1;
    }
    ++(*pos);

    int matched = 0;
    int allow_more = 0;
    int fallthrough = 0;
    int status = 0;
    int saw_esac = 0;

    while (*pos < list->count) {
        skip_newlines(list, pos);
        if (*pos >= list->count)
            break;
        if (tok_is_word(&list->items[*pos], "esac")) {
            saw_esac = 1;
            ++(*pos);
            break;
        }

        if (list->items[*pos].type == TOK_LPAREN)
            ++(*pos);

        int this_match = 0;
        while (*pos < list->count && list->items[*pos].type != TOK_RPAREN) {
            Token *t = &list->items[*pos];
            if (t->type == TOK_WORD) {
                if (execute && !fallthrough && (!matched || allow_more)) {
                    char *pat[2]; int npat = 0;
                    if (expand_word_list(t->value, pat, &npat, 2, 1) != 0) { free(subject); return -1; }
                    if (npat == 1 && (t->quoted ? !strcmp(pat[0], subject) : pattern_matches(pat[0], subject)))
                        this_match = 1;
                    for (int k = 0; k < npat; ++k) free(pat[k]);
                }
                ++(*pos);
            } else if (t->type == TOK_PIPE) {
                ++(*pos);
            } else {
                fprintf(stderr, "voish: syntax error in case pattern\n");
                free(subject);
                return -1;
            }
        }
        if (*pos >= list->count || list->items[*pos].type != TOK_RPAREN) {
            fprintf(stderr, "voish: syntax error: expected ')'\n");
            free(subject);
            return -1;
        }
        ++(*pos);
        skip_newlines(list, pos);

        int body_start = *pos;
        int scan = body_start;
        int dummy_exit = 0, dummy_status = 0;
        const char *esac_stop[] = {"esac", NULL};
        if (eval_list(list, &scan, esac_stop, 0, 0, NULL, &dummy_exit,
                      &dummy_status) != 0) {
            free(subject);
            return -1;
        }

        int term = (scan < list->count) ? (int)list->items[scan].type : -1;
        if (execute && (fallthrough || (this_match && (!matched || allow_more)))) {
            matched = 1;
            allow_more = term == TOK_DSEMI_AMP;
            fallthrough = term == TOK_SEMI_AMP;
            int p = body_start;
            int st = 0;
            if (eval_list(list, &p, esac_stop, 0, 1, h, should_exit, &st) != 0) {
                free(subject);
                return -1;
            }
            status = st;
        }

        if (term == TOK_DSEMI || term == TOK_DSEMI_AMP || term == TOK_SEMI_AMP) {
            *pos = scan + 1;
            continue;
        }
        *pos = scan;
        break;
    }

    if (!saw_esac) {
        if (*pos >= list->count || !tok_is_word(&list->items[*pos], "esac")) {
            fprintf(stderr, "voish: syntax error: expected 'esac'\n");
            free(subject);
            return -1;
        }
        ++(*pos);
    }

    free(subject);
    if (execute)
        voish_last_status = status;
    *out_status = status;
    return 0;
}

static int is_function_definition(TokenList *list, int pos)
{
    if (pos >= list->count)
        return 0;
    if (tok_is_word(&list->items[pos], "function")) {
        int i = pos + 1;
        if (i >= list->count || list->items[i].type != TOK_WORD)
            return 0;
        ++i;
        if (i < list->count && list->items[i].type == TOK_LPAREN) {
            ++i;
            if (i < list->count && list->items[i].type == TOK_RPAREN)
                ++i;
            else
                return 0;
        }
        while (i < list->count && list->items[i].type == TOK_NEWLINE)
            ++i;
        return i < list->count && tok_is_word(&list->items[i], "{");
    }

    if (list->items[pos].type != TOK_WORD)
        return 0;
    int i = pos + 1;
    if (i >= list->count || list->items[i].type != TOK_LPAREN)
        return 0;
    ++i;
    if (i >= list->count || list->items[i].type != TOK_RPAREN)
        return 0;
    ++i;
    while (i < list->count && list->items[i].type == TOK_NEWLINE)
        ++i;
    return i < list->count && tok_is_word(&list->items[i], "{");
}

static int eval_function_definition(TokenList *list, int *pos, int execute)
{
    int i = *pos;
    const char *name = NULL;
    if (tok_is_word(&list->items[i], "function")) {
        ++i;
        if (i >= list->count || list->items[i].type != TOK_WORD)
            return -1;
        name = list->items[i].value;
        ++i;
        if (i < list->count && list->items[i].type == TOK_LPAREN) {
            ++i;
            if (i < list->count && list->items[i].type == TOK_RPAREN)
                ++i;
        }
    } else {
        name = list->items[i].value;
        i += 3; /* name ( ) */
    }
    while (i < list->count && list->items[i].type == TOK_NEWLINE)
        ++i;
    if (i >= list->count || !tok_is_word(&list->items[i], "{"))
        return -1;
    ++i;

    int body_start = i;
    int depth = 1;
    while (i < list->count && depth > 0) {
        if (tok_is_word(&list->items[i], "{"))
            ++depth;
        else if (tok_is_word(&list->items[i], "}"))
            --depth;
        if (depth == 0)
            break;
        ++i;
    }
    if (i >= list->count || depth != 0) {
        fprintf(stderr, "voish: syntax error: expected '}'\n");
        return -1;
    }

    TokenList body = *list;
    body.count = i;
    int check = body_start, ex = 0, st = 0;
    if (eval_list(&body, &check, NULL, 0, 0, NULL, &ex, &st) != 0 || check != i)
        return -1;

    if (execute) {
        if (shell_define_function(name, &list->items[body_start], i - body_start) == -1) {
            fprintf(stderr, "voish: function definition failed\n");
            return -1;
        }
    }
    *pos = i + 1;
    return 0;
}

static int dbracket_evaluate = 1;

static int dbracket_operand(const Token *t, char *buf, size_t size)
{
    buf[0] = '\0';
    if (!t || !t->value || size == 0)
        return 0;
    if (!dbracket_evaluate) {
        snprintf(buf, size, "%s", t->value);
        return 0;
    }
    char *w[2];
    int wc = 0;
    if (expand_word_list(t->value, w, &wc, 2, 1) == -1)
        return -1;
    if (wc > 0) {
        snprintf(buf, size, "%s", w[0]);
        for (int i = 0; i < wc; ++i)
            free(w[i]);
    }
    return 0;
}

static int dbracket_primary(TokenList *list, int *i, int end, int *ok);

static int dbracket_not(TokenList *list, int *i, int end, int *ok)
{
    if (*i < end && tok_is_word(&list->items[*i], "!")) {
        ++(*i);
        int v = 0;
        if (dbracket_not(list, i, end, &v) != 0)
            return -1;
        *ok = !v;
        return 0;
    }
    return dbracket_primary(list, i, end, ok);
}

static int dbracket_and(TokenList *list, int *i, int end, int *ok)
{
    if (dbracket_not(list, i, end, ok) != 0)
        return -1;
    while (*i < end &&
           (list->items[*i].type == TOK_AND ||
            tok_is_word(&list->items[*i], "&&"))) {
        ++(*i);
        int rhs = 0;
        int saved_eval = dbracket_evaluate;
        if (!*ok) dbracket_evaluate = 0;
        int rc = dbracket_not(list, i, end, &rhs);
        dbracket_evaluate = saved_eval;
        if (rc != 0) return -1;
        *ok = (*ok && rhs);
    }
    return 0;
}

static int dbracket_or(TokenList *list, int *i, int end, int *ok)
{
    if (dbracket_and(list, i, end, ok) != 0)
        return -1;
    while (*i < end &&
           (list->items[*i].type == TOK_OR ||
            tok_is_word(&list->items[*i], "||"))) {
        ++(*i);
        int rhs = 0;
        int saved_eval = dbracket_evaluate;
        if (*ok) dbracket_evaluate = 0;
        int rc = dbracket_and(list, i, end, &rhs);
        dbracket_evaluate = saved_eval;
        if (rc != 0) return -1;
        *ok = (*ok || rhs);
    }
    return 0;
}

static int dbracket_primary(TokenList *list, int *i, int end, int *ok)
{
    if (*i >= end)
        return -1;

    if (list->items[*i].type == TOK_LPAREN) {
        ++(*i);
        if (dbracket_or(list, i, end, ok) != 0)
            return -1;
        if (*i >= end || list->items[*i].type != TOK_RPAREN)
            return -1;
        ++(*i);
        return 0;
    }

    if (list->items[*i].type != TOK_WORD || !list->items[*i].value)
        return -1;

    char lbuf[VOISH_MAX_INPUT];
    if (dbracket_operand(&list->items[*i], lbuf, sizeof(lbuf)) == -1)
        return -1;
    const char *left = lbuf;
    ++(*i);

    if (*i < end && (list->items[*i].type == TOK_WORD ||
                     list->items[*i].type == TOK_IN ||
                     list->items[*i].type == TOK_OUT)) {
        const char *op = list->items[*i].type == TOK_IN ? "<" :
                         list->items[*i].type == TOK_OUT ? ">" :
                         list->items[*i].value;
        if (op && (!strcmp(op, "<") || !strcmp(op, ">") ||
                   !strcmp(op, "=") || !strcmp(op, "==") ||
                   !strcmp(op, "!=") || !strcmp(op, "=~") ||
                   !strcmp(op, "-eq") || !strcmp(op, "-ne") ||
                   !strcmp(op, "-lt") || !strcmp(op, "-le") ||
                   !strcmp(op, "-gt") || !strcmp(op, "-ge"))) {
            ++(*i);
            if (*i >= end || list->items[*i].type != TOK_WORD)
                return -1;
            char rbuf[VOISH_MAX_INPUT];
            if (dbracket_operand(&list->items[*i], rbuf, sizeof(rbuf)) == -1)
                return -1;
            const char *right = rbuf;
            int quoted = list->items[*i].quoted;
            ++(*i);

            if (!strcmp(op, "<")) {
                *ok = strcmp(left, right) < 0;
            } else if (!strcmp(op, ">")) {
                *ok = strcmp(left, right) > 0;
            } else if (!strcmp(op, "=") || !strcmp(op, "==")) {
                *ok = quoted ? !strcmp(left, right) : (fnmatch(right, left, 0) == 0);
            } else if (!strcmp(op, "!=")) {
                *ok = quoted ? strcmp(left, right) != 0 : (fnmatch(right, left, 0) != 0);
            } else if (!strcmp(op, "=~")) {
                regex_t re;
                if (regcomp(&re, right, REG_EXTENDED) != 0) {
                    *ok = 0;
                } else {
                    *ok = regexec(&re, left, 0, NULL, 0) == 0;
                    regfree(&re);
                }
            } else {
                long long a = strtoll(left, NULL, 10);
                long long b = strtoll(right, NULL, 10);
                if (!strcmp(op, "-eq")) *ok = a == b;
                else if (!strcmp(op, "-ne")) *ok = a != b;
                else if (!strcmp(op, "-lt")) *ok = a < b;
                else if (!strcmp(op, "-le")) *ok = a <= b;
                else if (!strcmp(op, "-gt")) *ok = a > b;
                else *ok = a >= b;
            }
            return 0;
        }
    }

    if (!strcmp(left, "-n") || !strcmp(left, "-z") ||
        !strcmp(left, "-e") || !strcmp(left, "-f") ||
        !strcmp(left, "-d") || !strcmp(left, "-r") ||
        !strcmp(left, "-w") || !strcmp(left, "-x") ||
        !strcmp(left, "-s") || !strcmp(left, "-L") ||
        !strcmp(left, "-h")) {
        if (*i >= end || list->items[*i].type != TOK_WORD)
            return -1;
        char abuf[VOISH_MAX_INPUT];
        if (dbracket_operand(&list->items[*i], abuf, sizeof(abuf)) == -1)
            return -1;
        const char *arg = abuf;
        ++(*i);
        struct stat st;
        if (!strcmp(left, "-n")) *ok = *arg != '\0';
        else if (!strcmp(left, "-z")) *ok = *arg == '\0';
        else if (!strcmp(left, "-e")) *ok = stat(arg, &st) == 0;
        else if (!strcmp(left, "-f")) *ok = stat(arg, &st) == 0 && S_ISREG(st.st_mode);
        else if (!strcmp(left, "-d")) *ok = stat(arg, &st) == 0 && S_ISDIR(st.st_mode);
        else if (!strcmp(left, "-r")) *ok = access(arg, R_OK) == 0;
        else if (!strcmp(left, "-w")) *ok = access(arg, W_OK) == 0;
        else if (!strcmp(left, "-x")) *ok = access(arg, X_OK) == 0;
        else if (!strcmp(left, "-s")) *ok = stat(arg, &st) == 0 && st.st_size > 0;
        else *ok = lstat(arg, &st) == 0 && S_ISLNK(st.st_mode);
        return 0;
    }

    *ok = *left != '\0';
    return 0;
}

static int eval_dbracket(TokenList *list, int *pos, int execute, int *out_status)
{
    ++(*pos); /* [[ */
    int start = *pos;
    int end = start;
    while (end < list->count && !tok_is_word(&list->items[end], "]]"))
        ++end;
    if (end >= list->count) {
        fprintf(stderr, "voish: syntax error: expected ']]'\n");
        return -1;
    }

    int i = start;
    int ok = 0;
    int saved_eval = dbracket_evaluate;
    dbracket_evaluate = execute;
    int rc = dbracket_or(list, &i, end, &ok);
    dbracket_evaluate = saved_eval;
    if (rc != 0 || i != end) {
        fprintf(stderr, "voish: syntax error in [[ ]]\n");
        return -1;
    }
    if (execute)
        voish_last_status = ok ? 0 : 1;
    *out_status = ok ? 0 : 1;
    *pos = end + 1;
    return 0;
}

static int eval_unit(TokenList *list, int *pos, int background, int execute,
                     VoishHistory *h, int *should_exit, int *out_status);

static int eval_unit_body(TokenList *list, int *pos, int background, int execute,
                          VoishHistory *h, int *should_exit, int *out_status);

static int eval_token_pipeline(TokenList *list, int *pos, int background, int execute,
                               VoishHistory *h, int *should_exit, int *out_status)
{
    /* Stage spans retain raw words: expand inside each child, never in parent. */
    Pipeline *pl = calloc(1, sizeof(*pl));
    if (!pl) return -1;
    int p = *pos;
    int rc = -1;
    for (;;) {
        if (p >= list->count || pl->count >= VOISH_MAX_COMMANDS) goto done;
        int start = p, ex = 0, st = 0;
        int scan_rc = eval_unit_body(list, &p, 0, 0, h, &ex, &st);
        if (scan_rc != 0 || p <= start) goto done;
        Command *c = &pl->commands[pl->count++];
        c->stage_tokens = &list->items[start];
        c->stage_count = p - start;
        if (p >= list->count || list->items[p].type != TOK_PIPE) break;
        ++p;
        skip_newlines(list, &p);
        if (p >= list->count) goto done;
    }
    if (!execute) {
        *out_status = 0;
    } else if (pl->count > 1 || background) {
        pl->background = background;
        *out_status = execute_pipeline(pl, h);
        voish_last_status = *out_status;
    } else {
        rc = eval_unit_body(list, pos, 0, 1, h, should_exit, out_status);
        goto done;
    }
    *pos = p;
    rc = 0;
done:
    if (rc != 0 && !voish_runtime_error) fprintf(stderr, "voish: syntax error in pipeline\n");
    free(pl);
    return rc;
}

int shell_execute_stage(Token *tokens, int count, VoishHistory *history)
{
    TokenList stage;
    if (token_copy_range(tokens, count, &stage) != 0) return 1;
    voish_interactive = 0;
    voish_returning = voish_loop_break = voish_loop_continue = voish_interrupted = 0;
    stage_child = 1;
    for (int i = 0; i < count; ++i)
        if (tokens[i].type == TOK_SEMI || tokens[i].type == TOK_NEWLINE ||
            tokens[i].type == TOK_AND || tokens[i].type == TOK_OR || tokens[i].type == TOK_PIPE)
            stage_child = 0;
    int pos = 0, ex = 0, st = 0;
    int rc = eval_list(&stage, &pos, NULL, 0, 1, history, &ex, &st);
    free_token_list(&stage);
    return rc == 0 ? st : 2;
}

static int eval_unit(TokenList *list, int *pos, int background, int execute,
                      VoishHistory *h, int *should_exit, int *out_status)
{
    return eval_token_pipeline(list, pos, background, execute, h, should_exit, out_status);
}

static int eval_unit_body(TokenList *list, int *pos, int background, int execute,
                          VoishHistory *h, int *should_exit, int *out_status)
{
    if (*pos >= list->count)
        return -1;

    if (execute) {
        if (list->items[*pos].type == TOK_LPAREN || tok_is_word(&list->items[*pos], "{") ||
            tok_is_word(&list->items[*pos], "if") || tok_is_word(&list->items[*pos], "for") ||
            tok_is_word(&list->items[*pos], "while") || tok_is_word(&list->items[*pos], "until") ||
            tok_is_word(&list->items[*pos], "case")) stage_child = 0;
    }

    if (is_function_definition(list, *pos))
        return eval_function_definition(list, pos, execute);

    if (tok_is_word(&list->items[*pos], "[["))
        return eval_dbracket(list, pos, execute, out_status);

    if (tok_is_word(&list->items[*pos], "for") || tok_is_word(&list->items[*pos], "while") ||
        tok_is_word(&list->items[*pos], "until") || tok_is_word(&list->items[*pos], "case")) {
        const char *kw = list->items[*pos].value;
        int after = *pos, ex = 0, st = 0, rc;
        if (!strcmp(kw, "for")) rc = eval_for_statement(list, &after, 0, h, &ex, &st);
        else if (!strcmp(kw, "case")) rc = eval_case_statement(list, &after, 0, h, &ex, &st);
        else rc = eval_while_statement(list, &after, 0, h, &ex, &st, !strcmp(kw, "until"));
        if (rc != 0) return -1;
        Command redir;
        int saved[3];
        int applied = parse_compound_redirs(list, &after, &redir, execute, saved);
        if (applied < 0 && voish_runtime_error) {
            *pos = after; *out_status = voish_last_status = 1; return 0;
        }
        if (applied < 0) return -1;
        if (execute) {
            if (!strcmp(kw, "for")) rc = eval_for_statement(list, pos, 1, h, should_exit, out_status);
            else if (!strcmp(kw, "case")) rc = eval_case_statement(list, pos, 1, h, should_exit, out_status);
            else rc = eval_while_statement(list, pos, 1, h, should_exit, out_status, !strcmp(kw, "until"));
        }
        if (applied) restore_parent_redirections(saved);
        free_command_redirs(&redir);
        *pos = after;
        return rc;
    }
    if (tok_is_word(&list->items[*pos], "function")) {
        fprintf(stderr, "voish: syntax error: bad function definition\n");
        return -1;
    }

    if (tok_is_word(&list->items[*pos], "if")) {
        int scan = *pos;
        int dummy = 0, dry_exit = 0;
        if (eval_if_statement(list, &scan, 0, h, &dry_exit, &dummy) != 0)
            return -1;

        Command redir_cmd;
        int saved[3];
        int applied = parse_compound_redirs(list, &scan, &redir_cmd, execute, saved);
        if (applied < 0 && voish_runtime_error) {
            *pos = scan; *out_status = voish_last_status = 1; return 0;
        }
        if (applied < 0)
            return -1;
        if (!execute) {
            free_command_redirs(&redir_cmd);
            *pos = scan;
            *out_status = 0;
            return 0;
        }

        int status = *out_status;
        int rc = eval_if_statement(list, pos, execute, h, should_exit, &status);
        if (applied)
            restore_parent_redirections(saved);
        free_command_redirs(&redir_cmd);
        if (rc != 0)
            return -1;
        *pos = scan;
        *out_status = status;
        return 0;
    }

    if (tok_is_word(&list->items[*pos], "{")) {
        const char *brace_stop[] = {"}", NULL};
        int scan = *pos + 1;
        int dummy = 0, dry_exit = 0;
        if (eval_list(list, &scan, brace_stop, 0, 0, h, &dry_exit, &dummy) != 0)
            return -1;
        if (scan >= list->count || !tok_is_word(&list->items[scan], "}")) {
            fprintf(stderr, "voish: syntax error: expected '}'\n");
            return -1;
        }
        ++scan;

        Command redir_cmd;
        int saved[3];
        int applied = parse_compound_redirs(list, &scan, &redir_cmd, execute, saved);
        if (applied < 0 && voish_runtime_error) {
            *pos = scan; *out_status = voish_last_status = 1; return 0;
        }
        if (applied < 0)
            return -1;
        if (!execute) {
            free_command_redirs(&redir_cmd);
            *pos = scan;
            *out_status = 0;
            return 0;
        }

        ++(*pos);
        int rc = eval_list(list, pos, brace_stop, 0, execute, h, should_exit, out_status);
        if (applied)
            restore_parent_redirections(saved);
        free_command_redirs(&redir_cmd);
        if (rc != 0)
            return -1;
        *pos = scan;
        return 0;
    }

    if (list->items[*pos].type == TOK_LPAREN) {
        return eval_subshell(list, pos, execute, h, should_exit, out_status);
    }

    if (!execute) {
        *out_status = 0;
        return skip_simple_unit(list, pos);
    }

    if (expand_alias_in_tokens(list, *pos) == -1) {
        fprintf(stderr, "voish: alias expansion overflow\n");
        return -1;
    }

    Pipeline *pl = calloc(1, sizeof(*pl));
    if (!pl) return -1;
    voish_cmdsub_status = 0;
    if (parse_pipeline(list->items, list->count, pos, pl) == -1) {
        free(pl);
        voish_runtime_error = 1;
        if (!voish_unbound_error)
            fprintf(stderr, "voish: expansion failed or word limit exceeded\n");
        return -1;
    }
    pl->background = background;
    int st = run_one(pl, h, should_exit);
    free_pipeline(pl);
    free(pl);
    voish_last_status = st;
    voish_interrupted = 0;
    *out_status = st;
    return 0;
}

static int eval_and_or(TokenList *list, int *pos, int execute,
                       VoishHistory *h, int *should_exit, int *out_status)
{
    int status = *out_status;
    TokenType prev_op = TOK_SEMI;

    for (;;) {
        skip_newlines(list, pos);
        if (*pos >= list->count || is_terminator_tok(&list->items[*pos])) {
            fprintf(stderr, "voish: syntax error near unexpected operator\n");
            return -1;
        }

        if (tok_is_word(&list->items[*pos], "then") ||
            tok_is_word(&list->items[*pos], "elif") ||
            tok_is_word(&list->items[*pos], "else") ||
            tok_is_word(&list->items[*pos], "fi") ||
            tok_is_word(&list->items[*pos], "do") ||
            tok_is_word(&list->items[*pos], "done") ||
            tok_is_word(&list->items[*pos], "esac") ||
            tok_is_word(&list->items[*pos], "}")) {
            fprintf(stderr, "voish: syntax error near unexpected token '%s'\n",
                    list->items[*pos].value);
            return -1;
        }

        int negate = 0;
        if (tok_is_word(&list->items[*pos], "!") &&
            *pos + 1 < list->count &&
            !is_terminator_tok(&list->items[*pos + 1])) {
            negate = 1;
            ++(*pos);
            skip_newlines(list, pos);
            if (*pos >= list->count) {
                fprintf(stderr, "voish: syntax error after '!'\n");
                return -1;
            }
        }

        int run_this = execute;
        if (prev_op == TOK_AND && status != 0)
            run_this = 0;
        else if (prev_op == TOK_OR && status == 0)
            run_this = 0;

        int bg = 0;
        int unit_status = status;
        int probe = *pos, px = 0, ps = 0;
        if (execute && eval_unit(list, &probe, 0, 0, h, &px, &ps) != 0) {
            return -1;
        }
        int conditional = negate || (probe < list->count &&
            (list->items[probe].type == TOK_AND || list->items[probe].type == TOK_OR));
        if (conditional && run_this) ++voish_cond_depth;
        int unit_rc = eval_unit(list, pos, bg, run_this, h, should_exit, &unit_status);
        if (conditional && run_this) --voish_cond_depth;
        if (unit_rc != 0) return -1;
        if (run_this)
            status = negate ? !unit_status : unit_status;
        if (*should_exit)
            break;

        if (*pos < list->count &&
            (list->items[*pos].type == TOK_AND || list->items[*pos].type == TOK_OR)) {
            prev_op = list->items[*pos].type;
            ++(*pos);
            skip_newlines(list, pos);
            if (*pos >= list->count || is_terminator_tok(&list->items[*pos])) {
                fprintf(stderr, "voish: syntax error near unexpected end of command\n");
                return -1;
            }
            continue;
        }
        if (run_this && !conditional && voish_opt_errexit && status && !voish_cond_depth)
            *should_exit = 1;
        break;
    }

    *out_status = status;
    if (execute)
        voish_last_status = status;
    return 0;
}

static int eval_list_impl(TokenList *list, int *pos, const char *const *stop_kws,
                          int stop_rparen, int execute, VoishHistory *h,
                          int *should_exit, int *out_status);

static int eval_list(TokenList *list, int *pos, const char *const *stop_kws,
                     int stop_rparen, int execute, VoishHistory *h,
                     int *should_exit, int *out_status)
{
    static int depth;
    if (depth >= VOISH_MAX_CALL_DEPTH) {
        fprintf(stderr, "voish: command nesting limit exceeded\n");
        return -1;
    }
    ++depth;
    int rc = eval_list_impl(list, pos, stop_kws, stop_rparen, execute, h, should_exit, out_status);
    --depth;
    return rc;
}

static int eval_list_impl(TokenList *list, int *pos, const char *const *stop_kws,
                          int stop_rparen, int execute, VoishHistory *h,
                          int *should_exit, int *out_status)
{
    int status = execute ? voish_last_status : 0;

    while (*pos < list->count && (!execute || (!*should_exit &&
           !voish_returning && !voish_loop_break && !voish_loop_continue &&
           !voish_interrupted))) {
        if (execute && voish_sigchld) { voish_sigchld = 0; jobs_reap(); }
        skip_newlines(list, pos);
        if (*pos >= list->count)
            break;

        if (stop_rparen && list->items[*pos].type == TOK_RPAREN)
            break;

        if (is_stop_keyword(&list->items[*pos], stop_kws))
            break;

        if (list->items[*pos].type == TOK_DSEMI || list->items[*pos].type == TOK_DSEMI_AMP || list->items[*pos].type == TOK_SEMI_AMP)
            break;

        if (list->items[*pos].type == TOK_SEMI ||
            list->items[*pos].type == TOK_AND ||
            list->items[*pos].type == TOK_OR ||
            list->items[*pos].type == TOK_BACKGROUND ||
            list->items[*pos].type == TOK_PIPE ||
            list->items[*pos].type == TOK_RPAREN) {
            fprintf(stderr, "voish: syntax error near unexpected operator\n");
            return -1;
        }

        int end = *pos, ex = 0, st = 0;
        if (execute && eval_and_or(list, &end, 0, h, &ex, &st) != 0) return -1;
        if (execute && end < list->count && list->items[end].type == TOK_BACKGROUND) {
            Pipeline *async = calloc(1, sizeof(*async));
            if (!async) return -1;
            async->count = 1;
            async->background = 1;
            async->commands[0].stage_tokens = &list->items[*pos];
            async->commands[0].stage_count = end - *pos;
            status = execute_pipeline(async, h);
            free(async);
            voish_last_status = status;
            *pos = end;
        } else if (eval_and_or(list, pos, execute, h, should_exit, &status) != 0)
            return -1;
        if (execute && (*should_exit || voish_returning || voish_loop_break ||
            voish_loop_continue || voish_interrupted))
            break;

        if (*pos >= list->count)
            break;

        if (stop_rparen && list->items[*pos].type == TOK_RPAREN)
            break;

        if (is_stop_keyword(&list->items[*pos], stop_kws))
            break;

        if (list->items[*pos].type == TOK_DSEMI || list->items[*pos].type == TOK_DSEMI_AMP || list->items[*pos].type == TOK_SEMI_AMP)
            break;

        if (list->items[*pos].type == TOK_BACKGROUND) {
            ++(*pos);
            skip_newlines(list, pos);
            continue;
        }

        if (list->items[*pos].type == TOK_SEMI ||
            list->items[*pos].type == TOK_NEWLINE) {
            ++(*pos);
            skip_newlines(list, pos);
            continue;
        }

        fprintf(stderr, "voish: syntax error near unexpected token\n");
        return -1;
    }

    *out_status = status;
    return 0;
}


int shell_run_string(const char *line, VoishHistory *history, int *should_exit)
{
    stage_child = 0;
    if (!line)
        return voish_last_status;

    voish_syntax_error = 0;
    voish_unbound_error = 0;
    voish_runtime_error = 0;

    TokenList list;
    int n = tokenize_line(line, &list);
    if (n < 0) {
        voish_syntax_error = 1;
        voish_last_status = 2;
        return 2;
    }
    if (n == 0) {
        free_token_list(&list);
        return voish_last_status;
    }

    /* Validate the whole input before running anything, so a syntax error
     * later in the line never leaves earlier commands half-executed. */
    int vpos = 0, vexit = 0, vstatus = 0;
    if (eval_list(&list, &vpos, NULL, 0, 0, history, &vexit, &vstatus) != 0 ||
        vpos < list.count) {
        if (vpos < list.count)
            fprintf(stderr, "voish: syntax error near unexpected token\n");
        free_token_list(&list);
        voish_syntax_error = 1;
        voish_last_status = 2;
        return 2;
    }

    int pos = 0;
    int status = voish_last_status;
    if (eval_list(&list, &pos, NULL, 0, 1, history, should_exit, &status) != 0) {
        free_token_list(&list);
        voish_syntax_error = 1;
        voish_last_status = voish_unbound_error == 1 ? 127 : voish_runtime_error ? 1 : 2;
        return voish_last_status;
    }

    if (!*should_exit && !voish_returning && !voish_loop_break &&
        !voish_loop_continue && pos < list.count) {
        fprintf(stderr, "voish: syntax error near unexpected token '%s'\n",
                list.items[pos].value ? list.items[pos].value : ")");
        free_token_list(&list);
        voish_syntax_error = 1;
        voish_last_status = 2;
        return 2;
    }

    free_token_list(&list);
    voish_last_status = status;
    return status;
}

/* Split input at complete-command boundaries, keeping heredoc bodies intact. */
static int split_chunks(const char *text, char ***out_items, size_t *out_count)
{
    char **items = NULL;
    size_t count = 0, cap = 0;
    char *acc = NULL;
    size_t len = 0, acap = 0;
    const char *p = text;

    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t l = nl ? (size_t)(nl - p) : strlen(p);
        if (len + l + 2 > acap) {
            size_t nc = (acap ? acap * 2 : 256) + l;
            char *q = realloc(acc, nc);
            if (!q)
                goto fail;
            acc = q;
            acap = nc;
        }
        if (len)
            acc[len++] = '\n';
        memcpy(acc + len, p, l);
        len += l;
        acc[len] = '\0';
        p += l;
        if (*p == '\n')
            ++p;

        if (parser_input_complete(acc) || !*p) {
            if (count == cap) {
                size_t nc = cap ? cap * 2 : 8;
                char **q = realloc(items, nc * sizeof(*q));
                if (!q)
                    goto fail;
                items = q;
                cap = nc;
            }
            items[count] = strdup(acc);
            if (!items[count])
                goto fail;
            ++count;
            len = 0;
            acc[0] = '\0';
        }
    }

    free(acc);
    *out_items = items;
    *out_count = count;
    return 0;

fail:
    free(acc);
    for (size_t i = 0; i < count; ++i)
        free(items[i]);
    free(items);
    return -1;
}

/* Validate and execute each complete command before consuming the next. */
int shell_run_text(const char *text, VoishHistory *history, int *should_exit)
{
    char **chunks = NULL;
    size_t count = 0;
    if (split_chunks(text, &chunks, &count) != 0) {
        voish_last_status = 2;
        return 2;
    }

    for (size_t i = 0; i < count; ++i) {
        if (*should_exit || voish_returning || voish_loop_break || voish_loop_continue)
            break;
        (void)shell_run_string(chunks[i], history, should_exit);
        if (voish_syntax_error && voish_syntax_error_fatal) break;
    }

    for (size_t i = 0; i < count; ++i)
        free(chunks[i]);
    free(chunks);
    return voish_last_status;
}

static int shell_run_stream(FILE *stream, VoishHistory *history, int *should_exit)
{
    char *line = NULL, *input = NULL;
    size_t line_capacity = 0, capacity = 0, length = 0;
    ssize_t n;
    while (!*should_exit && !voish_returning && !voish_loop_break && !voish_loop_continue &&
           (n = getline(&line, &line_capacity, stream)) >= 0) {
        if (length + (size_t)n + 1 > capacity) {
            size_t next_capacity = (length + (size_t)n + 1) * 2;
            char *next = realloc(input, next_capacity);
            if (!next) { voish_last_status = 1; goto done; }
            input = next; capacity = next_capacity;
        }
        memcpy(input + length, line, (size_t)n);
        length += (size_t)n; input[length] = '\0';
        if (parser_input_complete(input)) {
            shell_run_string(input, history, should_exit);
            length = 0;
            if (voish_syntax_error && voish_syntax_error_fatal) break;
        }
    }
    if (length && !*should_exit && !voish_returning)
        shell_run_string(input, history, should_exit);
    if (ferror(stream)) { perror("voish: input"); voish_last_status = 1; }
done:
    free(line);
    free(input);
    return voish_last_status;
}

int shell_run_file(const char *path, VoishHistory *history, int *should_exit)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        int open_errno = errno;
        perror(path);
        voish_last_status = (open_errno == ENOENT) ? 127 : 126;
        return voish_last_status;
    }

    (void)fcntl(fileno(f), F_SETFD, FD_CLOEXEC);
    /* A fork must not rewind a shared script offset via inherited stdio data. */
    setvbuf(f, NULL, _IONBF, 0);
    (void)shell_run_stream(f, history, should_exit);
    fclose(f);
    return voish_last_status;
}

void shell_load_config(VoishHistory *history, int *should_exit)
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    char path[4096];
    int n = 0;

    const char *home = getenv("HOME");
    if (home && *home) {
        n = snprintf(path, sizeof(path), "%s/.voishrc", home);
        if (n > 0 && (size_t)n < sizeof(path) && access(path, R_OK) == 0) {
            (void)shell_run_file(path, history, should_exit);
            return;
        }
    }

    if (xdg && *xdg) {
        n = snprintf(path, sizeof(path), "%s/voish/config", xdg);
    } else {
        const char *home = getenv("HOME");
        if (!home || !*home)
            return;
        n = snprintf(path, sizeof(path), "%s/.config/voish/config", home);
    }

    if (n <= 0 || (size_t)n >= sizeof(path))
        return;
    if (access(path, R_OK) != 0)
        return;

    (void)shell_run_file(path, history, should_exit);
}

void shell_loop(void)
{
    VoishHistory history;
    memset(&history, 0, sizeof(history));
    history.max_entries = VOISH_MAX_HISTORY;
    if (voish_interactive && history_init(&history) == -1) {
        fprintf(stderr, "voish: history initialization failed\n");
        return;
    }

    if (voish_interactive && voish_tty_fd >= 0) {
        while (tcgetpgrp(voish_tty_fd) != (voish_shell_pgid = getpgrp())) {
            signal(SIGTTIN, SIG_DFL);
            (void)kill(-voish_shell_pgid, SIGTTIN);
            signal(SIGTTIN, SIG_IGN);
        }
        pid_t self = getpid();
        (void)setpgid(self, self);
        voish_shell_pgid = getpgrp();
        (void)tcsetpgrp(voish_tty_fd, voish_shell_pgid);
    }

    int should_exit = 0;
    if (voish_interactive)
        shell_load_config(&history, &should_exit);

    if (!voish_interactive) {
        /* Do not buffer script stdin ahead of a command's read/cat. */
        setvbuf(stdin, NULL, _IONBF, 0);
        (void)shell_run_stream(stdin, &history, &should_exit);
        history_destroy(&history);
        return;
    }

    char *acc = NULL;
    size_t acc_len = 0;
    size_t acc_cap = 0;

    while (!should_exit) {
        if (voish_sigchld) {
            voish_sigchld = 0;
            jobs_reap();
        }
        if (voish_interactive)
            jobs_notify();

        char prompt[8192];
        if (voish_interactive) {
            if (acc_len > 0)
                snprintf(prompt, sizeof(prompt), "> ");
            else
                shell_prompt(prompt, sizeof(prompt));
        } else {
            prompt[0] = '\0';
        }

        char *line = terminal_readline(prompt, &history);
        if (!line) {
            if (voish_interrupted) {
                voish_interrupted = 0;
                voish_last_status = 130;
                acc_len = 0;
                if (acc)
                    acc[0] = '\0';
                continue;
            }
            if (acc_len > 0) {
                (void)shell_run_string(acc, &history, &should_exit);
                acc_len = 0;
            }
            break;
        }

        size_t llen = strlen(line);
        if (acc_len == 0 && llen == 0) {
            free(line);
            continue;
        }

        if (acc_len + llen + 2 > acc_cap) {
            size_t ncap = (acc_cap ? acc_cap * 2 : 512) + llen;
            char *p = realloc(acc, ncap);
            if (!p) {
                free(line);
                break;
            }
            acc = p;
            acc_cap = ncap;
        }

        if (acc_len > 0)
            acc[acc_len++] = '\n';
        memcpy(acc + acc_len, line, llen);
        acc_len += llen;
        acc[acc_len] = '\0';
        free(line);

        if (parser_input_complete(acc)) {
            if (voish_interactive && acc_len > 0)
                (void)history_add(&history, acc);
            (void)shell_run_string(acc, &history, &should_exit);
            acc_len = 0;
            acc[0] = '\0';
        }
    }

    free(acc);
    history_destroy(&history);
}
