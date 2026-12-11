#ifndef VOISH_H
#define VOISH_H

#define _POSIX_C_SOURCE 200809L

#include <signal.h>
#include <stddef.h>
#include <sys/types.h>

#define VOISH_VERSION "1.1.0"
#define VOISH_MAX_INPUT 65536
#define VOISH_MAX_ARGS 256
#define VOISH_MAX_HISTORY 500
#define VOISH_MAX_COMMANDS 64
#define VOISH_MAX_JOBS 64
#define VOISH_MAX_ALIASES 128
#define VOISH_MAX_FUNCTIONS 128
#define VOISH_MAX_CALL_DEPTH 128
#define VOISH_MAX_EXPANSION_DEPTH 16
#define VOISH_MAX_REDIRS 32

/* Shell values and export attributes are distinct from libc's environment. */
char *voish_getvar(const char *name);
int voish_setvar(const char *name, const char *value, int overwrite);
int voish_unsetvar(const char *name);
int voish_export_var(const char *name, int exported);
int voish_var_exported(const char *name);
void voish_vars_destroy(void);
#ifndef VOISH_ENV_IMPLEMENTATION
#define getenv voish_getvar
#define setenv voish_setvar
#define unsetenv voish_unsetvar
#endif

typedef struct {
    char **items;
    size_t count;
    size_t capacity;
    size_t max_entries;
    char *path;
} VoishHistory;

typedef enum {
    TOK_WORD,
    TOK_PIPE,
    TOK_AND,
    TOK_OR,
    TOK_SEMI,
    TOK_DSEMI,
    TOK_DSEMI_AMP,
    TOK_SEMI_AMP,
    TOK_NEWLINE,
    TOK_IN,
    TOK_HERESTRING,
    TOK_HEREDOC,
    TOK_HEREDOC_LITERAL,
    TOK_OUT,
    TOK_APPEND,
    TOK_ERR_OUT,
    TOK_ERR_APPEND,
    TOK_ERR_TO_OUT,
    TOK_OUT_TO_ERR,
    TOK_BOTH_OUT,
    TOK_BOTH_APPEND,
    TOK_BACKGROUND,
    TOK_LPAREN,
    TOK_RPAREN
} TokenType;

typedef struct {
    TokenType type;
    char *value;
    int quoted;
} Token;

typedef struct {
    Token *items;
    int count;
    int capacity;
} TokenList;

typedef struct {
    TokenType type;
    char *target;
} VoishRedir;

typedef struct {
    char *argv[VOISH_MAX_ARGS];
    int argc;
    char *env[VOISH_MAX_ARGS];
    int envc;
    VoishRedir redirs[VOISH_MAX_REDIRS];
    int redir_count;
    Token *stage_tokens;
    int stage_count;
} Command;

typedef struct {
    Command commands[VOISH_MAX_COMMANDS];
    int count;
    int background;
    int negate;
} Pipeline;

typedef enum {
    JOB_RUNNING,
    JOB_STOPPED,
    JOB_DONE
} JobState;

typedef struct {
    int id;
    pid_t pgid;
    pid_t *pids;
    int num_pids;
    int alive_count;
    JobState state;
    char *command;
    pid_t last_pid;
    int last_status;
} VoishJob;

extern volatile sig_atomic_t voish_interrupted;
extern volatile sig_atomic_t voish_sigchld;
extern int voish_last_status;
extern int voish_interactive;
extern int voish_login;
extern pid_t voish_shell_pgid;
extern pid_t voish_main_pid;
extern pid_t voish_last_bg_pid;
extern int voish_tty_fd;
extern int voish_script_argc;
extern char **voish_script_argv;
extern int voish_script_argv_owned;
extern int voish_syntax_error;
extern int voish_syntax_error_fatal;

/* Shell options (set -e / -u / -x / -o pipefail) */
extern int voish_opt_errexit;
extern int voish_opt_nounset;
extern int voish_opt_xtrace;
extern int voish_opt_pipefail;
extern int voish_unbound_error;
extern int voish_runtime_error;
extern int voish_cmdsub_status;

/* Function execution state */
extern int voish_func_depth;
extern int voish_returning;
extern int voish_return_status;
extern int voish_loop_depth;
extern int voish_loop_break;
extern int voish_loop_continue;
extern int voish_source_depth;

/* history.c */
int history_init(VoishHistory *history);
void history_destroy(VoishHistory *history);
int history_add(VoishHistory *history, const char *line);
void history_print(const VoishHistory *history);
void history_clear(VoishHistory *history);
void history_set_limit(VoishHistory *history, size_t max_entries);

/* terminal.c */
void terminal_init_tty(void);
void terminal_restore_tty(void);
char *terminal_readline(const char *prompt, VoishHistory *history);

/* completion.c */
void completion_complete(char *buf, size_t *len, size_t *cur, size_t max_len);

/* parser.c */
int tokenize_line(const char *line, TokenList *list);
void free_token_list(TokenList *list);
int token_list_splice(TokenList *list, int pos, const TokenList *sub);
int expand_word_list(const char *raw, char **out_words, int *out_count,
                     int max_words, int nosplit);
char *expand_heredoc_text(const char *body);
long long voish_eval_arith(const char *expr, int *err);
int parse_pipeline(Token *tokens, int count, int *position, Pipeline *pipeline);
void free_pipeline(Pipeline *pipeline);
int is_redir_token(TokenType type);
int parse_redirections(Token *tokens, int count, int *position, Command *command);
int parser_input_complete(const char *input);

/* builtins.c */
int builtin_is_builtin(const char *name);
int builtin_run(int argc, char **argv, VoishHistory *history,
                int *should_exit, int *handled);
const char *alias_lookup(const char *name);
void alias_destroy(void);
int voish_var_record_local(const char *name);
void voish_local_scope_push(void);
void voish_local_scope_pop(void);
void voish_set_positional_params(int count, char **params);
void voish_free_positional_params(void);
void voish_run_exit_trap(VoishHistory *history);
void voish_state_destroy(void);

/* executor.c */
int execute_pipeline(Pipeline *pipeline, VoishHistory *history);
int execute_stage_command(Command *command);
void voish_execvp(const char *command, char *const argv[]);

/* jobs.c */
void jobs_init(void);
void jobs_destroy(void);
int jobs_add(pid_t pgid, const pid_t *pids, int num_pids,
             JobState state, const char *command);
void jobs_update_pid(pid_t pid, int status);
void jobs_reap(void);
void jobs_notify(void);
void jobs_print(void);
VoishJob *jobs_find_by_id(int id);
VoishJob *jobs_most_recent(void);
int jobs_foreground(VoishJob *job, int cont);
int jobs_background(VoishJob *job, int cont);
int jobs_wait(pid_t pid);

/* shell.c */
void shell_init_cache(void);
void shell_set_prompt_format(const char *fmt);
int voish_pwd_is_valid(const char *pwd);
void shell_prompt(char *buffer, size_t size);
int shell_run_string(const char *line, VoishHistory *history, int *should_exit);
int shell_run_text(const char *text, VoishHistory *history, int *should_exit);
int shell_run_file(const char *path, VoishHistory *history, int *should_exit);
int shell_execute_stage(Token *tokens, int count, VoishHistory *history);
void shell_load_config(VoishHistory *history, int *should_exit);
void shell_loop(void);
int shell_define_function(const char *name, const Token *tokens, int count);
int shell_undef_function(const char *name);
int shell_has_function(const char *name);
int shell_invoke_function(const char *name, int argc, char **argv,
                          VoishHistory *history, int *should_exit, int *out_status);
void shell_functions_destroy(void);

#endif
