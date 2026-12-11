#define _POSIX_C_SOURCE 200809L
#include "voish.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

typedef struct {
    char *name;
    char *value;
} VoishAlias;

static VoishAlias aliases[VOISH_MAX_ALIASES];
static int alias_count = 0;

static const char *const BUILTIN_NAMES[] = {
    "exit", "exec", "cd", "pwd", "echo", "printf", "history",
    "export", "unset", "clear", "true", ":", "false", "type",
    "command", "alias", "unalias", "source", ".", "jobs", "fg", "bg",
    "set", "shift", "return", "local", "eval", "hash", "read", "getopts",
    "trap", "time", "break", "continue", "wait",
    NULL
};

int builtin_is_builtin(const char *name)
{
    if (!name)
        return 0;
    for (int i = 0; BUILTIN_NAMES[i]; ++i) {
        if (!strcmp(name, BUILTIN_NAMES[i]))
            return 1;
    }
    return 0;
}

const char *alias_lookup(const char *name)
{
    if (!name)
        return NULL;
    for (int i = 0; i < alias_count; ++i) {
        if (!strcmp(aliases[i].name, name))
            return aliases[i].value;
    }
    return NULL;
}

static int alias_set(const char *name, const char *value)
{
    if (!name || !*name)
        return -1;
    for (int i = 0; i < alias_count; ++i) {
        if (!strcmp(aliases[i].name, name)) {
            char *copy = strdup(value ? value : "");
            if (!copy)
                return -1;
            free(aliases[i].value);
            aliases[i].value = copy;
            return 0;
        }
    }
    if (alias_count >= VOISH_MAX_ALIASES) {
        fprintf(stderr, "voish: alias table full\n");
        return -1;
    }
    char *n_copy = strdup(name);
    char *v_copy = strdup(value ? value : "");
    if (!n_copy || !v_copy) {
        free(n_copy);
        free(v_copy);
        return -1;
    }
    aliases[alias_count].name = n_copy;
    aliases[alias_count].value = v_copy;
    ++alias_count;
    return 0;
}

static int alias_remove(const char *name)
{
    for (int i = 0; i < alias_count; ++i) {
        if (!strcmp(aliases[i].name, name)) {
            free(aliases[i].name);
            free(aliases[i].value);
            memmove(&aliases[i], &aliases[i + 1],
                    (size_t)(alias_count - i - 1) * sizeof(VoishAlias));
            --alias_count;
            return 0;
        }
    }
    return -1;
}

void alias_destroy(void)
{
    for (int i = 0; i < alias_count; ++i) {
        free(aliases[i].name);
        free(aliases[i].value);
    }
    alias_count = 0;
}

/* ---- local variables ---- */

typedef struct {
    char *name;
    char *old;
    int had;
    int exported;
} LocalSaved;

static LocalSaved *local_saved;
static int local_saved_count;
static int local_saved_cap;
static int local_marks[VOISH_MAX_CALL_DEPTH];
static int local_mark_count;

void voish_local_scope_push(void)
{
    if (local_mark_count < VOISH_MAX_CALL_DEPTH)
        local_marks[local_mark_count++] = local_saved_count;
}

void voish_local_scope_pop(void)
{
    if (local_mark_count <= 0)
        return;
    int mark = local_marks[--local_mark_count];
    while (local_saved_count > mark) {
        LocalSaved *s = &local_saved[--local_saved_count];
        if (s->had)
            setenv(s->name, s->old, 1);
        else
            unsetenv(s->name);
        (void)voish_export_var(s->name, s->exported);
        free(s->name);
        free(s->old);
    }
}

int voish_var_record_local(const char *name)
{
    if (!name || !*name)
        return -1;
    int scope_start = local_mark_count > 0
                          ? local_marks[local_mark_count - 1] : 0;
    for (int i = scope_start; i < local_saved_count; ++i) {
        if (!strcmp(local_saved[i].name, name))
            return 0; /* already saved in this scope */
    }
    if (local_saved_count >= local_saved_cap) {
        int nc = local_saved_cap ? local_saved_cap * 2 : 16;
        LocalSaved *p = realloc(local_saved, (size_t)nc * sizeof(*p));
        if (!p)
            return -1;
        local_saved = p;
        local_saved_cap = nc;
    }
    const char *cur = getenv(name);
    LocalSaved *s = &local_saved[local_saved_count];
    s->name = strdup(name);
    s->old = cur ? strdup(cur) : NULL;
    s->had = cur != NULL;
    s->exported = voish_var_exported(name);
    if (!s->name || (s->had && !s->old)) {
        free(s->name);
        free(s->old);
        return -1;
    }
    ++local_saved_count;
    return 0;
}

void voish_free_positional_params(void)
{
    if (!voish_script_argv_owned || !voish_script_argv)
        return;
    for (char **p = voish_script_argv; *p; ++p)
        free(*p);
    free(voish_script_argv);
    voish_script_argv = NULL;
    voish_script_argc = 0;
    voish_script_argv_owned = 0;
}

void voish_set_positional_params(int count, char **params)
{
    if (count < 0)
        count = 0;
    char **arr = calloc((size_t)count + 2, sizeof(char *));
    if (!arr)
        return;
    arr[0] = strdup(voish_script_argv && voish_script_argc > 0 ? voish_script_argv[0] : "voish");
    for (int i = 0; i < count; ++i)
        arr[i + 1] = strdup(params[i] ? params[i] : "");
    for (int i = 0; i <= count; ++i) {
        if (!arr[i]) {
            for (int j = 0; j <= count; ++j) free(arr[j]);
            free(arr);
            return;
        }
    }
    arr[count + 1] = NULL;
    voish_free_positional_params();
    voish_script_argv = arr;
    voish_script_argc = count + 1;
    voish_script_argv_owned = 1;
}

void voish_state_destroy(void)
{
    voish_free_positional_params();
    alias_destroy();
    while (local_mark_count) voish_local_scope_pop();
    free(local_saved);
    local_saved = NULL;
    local_saved_count = local_saved_cap = 0;
}

/* ---- read ---- */

static int run_read(int argc, char **argv)
{
    int raw = 0;
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1]) {
        if (!strcmp(argv[i], "--")) {
            ++i;
            break;
        }
        if (!strcmp(argv[i], "-r"))
            raw = 1;
        else if (!strcmp(argv[i], "-p") && i + 1 < argc)
            ++i;
        else
            break;
        ++i;
    }

    char *line = NULL;
    size_t cap = 128, got = 0;
    line = malloc(cap);
    if (!line) return 1;
    int result = 1, escaped = 0;
    for (;;) {
        char c;
        ssize_t nread = read(STDIN_FILENO, &c, 1);
        if (nread < 0 && errno == EINTR && !voish_interrupted) continue;
        if (nread <= 0) break;
        if (!raw && !escaped && c == '\\') { escaped = 1; continue; }
        if (c == '\n') {
            if (escaped) { escaped = 0; continue; }
            result = 0; break;
        }
        escaped = 0;
        if (got + 1 >= cap) {
            char *next = realloc(line, cap * 2);
            if (!next) { free(line); return 1; }
            line = next; cap *= 2;
        }
        if (c) line[got++] = c;
    }
    line[got] = '\0';

    if (i >= argc) {
        setenv("REPLY", line, 1);
        free(line);
        return result;
    }

    const char *ifs = getenv("IFS");
    if (!ifs)
        ifs = " \t\n";
    while (got && strchr(" \t\n", line[got - 1]) && strchr(ifs, line[got - 1]))
        line[--got] = '\0';
    char *p = line;
    while (*p && strchr(ifs, *p))
        ++p;
    for (int v = i; v < argc; ++v) {
        char *val = p;
        if (v == argc - 1) {
            p += strlen(p);
        } else {
            while (*p && !strchr(ifs, *p))
                ++p;
            if (*p) {
                *p++ = '\0';
                while (*p && strchr(ifs, *p))
                    ++p;
            }
        }
        setenv(argv[v], val, 1);
    }
    free(line);
    return result;
}

static char *exit_trap_cmd;

void voish_run_exit_trap(VoishHistory *history)
{
    if (!exit_trap_cmd)
        return;
    char *cmd = exit_trap_cmd;
    exit_trap_cmd = NULL;
    VoishHistory dummy;
    memset(&dummy, 0, sizeof(dummy));
    int should_exit = 0;
    int saved_status = voish_last_status;
    shell_run_string(cmd, history ? history : &dummy, &should_exit);
    if (!should_exit)
        voish_last_status = saved_status;
    free(cmd);
}

static void print_shell_quoted(const char *s)
{
    if (!s)
        s = "";
    if (!*s) {
        fputs("''", stdout);
        return;
    }
    for (const char *p = s; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || strchr("_-./:=@%+,", c))
            putchar(c);
        else {
            putchar('\\');
            putchar(c);
        }
    }
}

static int valid_identifier(const char *s)
{
    if (!s || (!isalpha((unsigned char)*s) && *s != '_'))
        return 0;
    for (const char *p = s + 1; *p; ++p) {
        if (!isalnum((unsigned char)*p) && *p != '_')
            return 0;
    }
    return 1;
}

static int resolve_in_path(const char *cmd, const char *path_env,
                           char *out, size_t out_size)
{
    if (!cmd || !*cmd)
        return 0;

    if (strchr(cmd, '/')) {
        if (access(cmd, X_OK) == 0) {
            snprintf(out, out_size, "%s", cmd);
            return 1;
        }
        return 0;
    }

    if (!path_env)
        path_env = "/usr/bin:/bin";

    const char *p = path_env;
    for (;;) {
        const char *colon = strchr(p, ':');
        size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
        char dir[2048];
        if (dlen == 0) {
            strcpy(dir, ".");
        } else if (dlen < sizeof(dir)) {
            memcpy(dir, p, dlen);
            dir[dlen] = '\0';
        } else {
            dir[0] = '\0';
        }

        if (dir[0] != '\0') {
            int n = snprintf(out, out_size, "%s/%s", dir, cmd);
            if (n > 0 && (size_t)n < out_size && access(out, X_OK) == 0)
                return 1;
        }

        if (!colon)
            break;
        p = colon + 1;
    }
    return 0;
}

static void print_one_escape(const char **p, int *stop_output)
{
    if (!(*p)[1]) {
        putchar('\\');
        return;
    }
    ++(*p);
    switch (**p) {
        case 'a': putchar('\a'); break;
        case 'b': putchar('\b'); break;
        case 'c': *stop_output = 1; break;
        case 'e': putchar('\033'); break;
        case 'f': putchar('\f'); break;
        case 'n': putchar('\n'); break;
        case 'r': putchar('\r'); break;
        case 't': putchar('\t'); break;
        case 'v': putchar('\v'); break;
        case '\\': putchar('\\'); break;
        case '"': putchar('"'); break;
        case '\'': putchar('\''); break;
        case '0': {
            unsigned int val = 0;
            int digits = 0;
            while (digits < 3 && (*p)[1] >= '0' && (*p)[1] <= '7') {
                val = (val << 3) + (unsigned int)(*++(*p) - '0');
                ++digits;
            }
            putchar((unsigned char)val);
            break;
        }
        case 'x': {
            unsigned int val = 0;
            int digits = 0;
            while (digits < 2 && isxdigit((unsigned char)(*p)[1])) {
                char h = *++(*p);
                val <<= 4;
                if (h >= '0' && h <= '9') val += (unsigned int)(h - '0');
                else if (h >= 'a' && h <= 'f') val += (unsigned int)(h - 'a' + 10);
                else val += (unsigned int)(h - 'A' + 10);
                ++digits;
            }
            if (digits > 0) {
                putchar((unsigned char)val);
            } else {
                putchar('\\');
                putchar('x');
            }
            break;
        }
        default:
            putchar('\\');
            putchar(**p);
            break;
    }
}

static void print_escaped_str(const char *s, int *stop_output)
{
    for (const char *p = s; *p && !*stop_output; ++p) {
        if (*p == '\\')
            print_one_escape(&p, stop_output);
        else
            putchar(*p);
    }
}

static int run_printf(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "voish: printf: usage: printf format [arguments]\n");
        return 2;
    }

    const char *fmt = argv[1];
    int arg_idx = 2;
    int status = 0;

    do {
        int start_idx = arg_idx;
        int stop = 0;

        for (const char *p = fmt; *p && !stop; ++p) {
            if (*p == '\\') {
                print_one_escape(&p, &stop);
            } else if (*p == '%') {
                ++p;
                if (!*p) {
                    putchar('%');
                    break;
                }
                if (*p == '%') {
                    putchar('%');
                    continue;
                }

                char spec_buf[64];
                size_t si = 0;
                spec_buf[si++] = '%';

                while (*p && strchr("-+ #0", *p) && si + 4 < sizeof(spec_buf))
                    spec_buf[si++] = *p++;
                while (*p && isdigit((unsigned char)*p) && si + 4 < sizeof(spec_buf))
                    spec_buf[si++] = *p++;
                if (*p == '.' && si + 4 < sizeof(spec_buf)) {
                    spec_buf[si++] = *p++;
                    while (*p && isdigit((unsigned char)*p) && si + 4 < sizeof(spec_buf))
                        spec_buf[si++] = *p++;
                }

                char conv = *p;
                const char *arg = (arg_idx < argc) ? argv[arg_idx++] : "";

                if (conv == 's') {
                    spec_buf[si++] = 's';
                    spec_buf[si] = '\0';
                    printf(spec_buf, arg);
                } else if (conv == 'q') {
                    print_shell_quoted(arg);
                } else if (conv == 'b') {
                    print_escaped_str(arg, &stop);
                } else if (conv == 'c') {
                    putchar((unsigned char)arg[0]);
                } else if (conv == 'd' || conv == 'i') {
                    char *end = NULL;
                    errno = 0;
                    long long val = *arg ? strtoll(arg, &end, 0) : 0;
                    if (*arg && (!end || *end != '\0' || errno == ERANGE)) {
                        fprintf(stderr, "voish: printf: %s: invalid number\n", arg);
                        status = 1;
                    }
                    spec_buf[si++] = 'l';
                    spec_buf[si++] = 'l';
                    spec_buf[si++] = conv;
                    spec_buf[si] = '\0';
                    printf(spec_buf, val);
                } else if (conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X') {
                    char *end = NULL;
                    errno = 0;
                    unsigned long long val = *arg ? strtoull(arg, &end, 0) : 0;
                    if (*arg && (!end || *end != '\0' || errno == ERANGE)) {
                        fprintf(stderr, "voish: printf: %s: invalid number\n", arg);
                        status = 1;
                    }
                    spec_buf[si++] = 'l';
                    spec_buf[si++] = 'l';
                    spec_buf[si++] = conv;
                    spec_buf[si] = '\0';
                    printf(spec_buf, val);
                } else {
                    putchar('%');
                    if (conv)
                        putchar(conv);
                    else
                        break;
                }
            } else {
                putchar(*p);
            }
        }

        if (stop || arg_idx == start_idx)
            break;
    } while (arg_idx < argc);

    return status;
}

static int parse_job_spec(const char *arg, VoishJob **out_job)
{
    if (!arg) {
        *out_job = jobs_most_recent();
        return *out_job ? 0 : -1;
    }
    const char *s = (*arg == '%') ? arg + 1 : arg;
    if (*s == '\0' || *s == '+' || *s == '%') {
        *out_job = jobs_most_recent();
        return *out_job ? 0 : -1;
    }
    char *end = NULL;
    long id = strtol(s, &end, 10);
    if (!end || *end != '\0' || id <= 0)
        return -1;
    *out_job = jobs_find_by_id((int)id);
    return *out_job ? 0 : -1;
}

int builtin_run(int argc, char **argv, VoishHistory *history,
                int *should_exit, int *handled)
{
    *handled = 1;
    if (!argc)
        return 0;
    const char *n = argv[0];

    if (!strcmp(n, "exit")) {
        if (argc > 1) {
            char *end = NULL;
            errno = 0;
            long v = strtol(argv[1], &end, 10);
            if (argv[1][0] == '\0' || !end || *end != '\0' || errno == ERANGE) {
                fprintf(stderr, "voish: exit: %s: numeric argument required\n", argv[1]);
                *should_exit = 1;
                voish_last_status = 2;
                return 2;
            }
            voish_last_status = (int)(v & 0xFF);
        }
        *should_exit = 1;
        return voish_last_status;
    }

    if (!strcmp(n, "return")) {
        int st = voish_last_status;
        if (argc > 1) {
            char *end = NULL;
            long v = strtol(argv[1], &end, 10);
            if (!argv[1][0] || !end || *end) {
                fprintf(stderr, "voish: return: %s: numeric argument required\n", argv[1]);
                st = 2;
            } else {
                st = (int)(v & 0xFF);
            }
        }
        if (voish_func_depth <= 0 && voish_source_depth <= 0) {
            fprintf(stderr, "voish: return: can only `return' from a function\n");
            return 1;
        }
        voish_returning = 1;
        voish_return_status = st;
        return st;
    }
    if (!strcmp(n, "local")) {
        if (!voish_func_depth) {
            fprintf(stderr, "voish: local: not in a function\n");
            return 1;
        }
        int status = 0;
        for (int i = 1; i < argc; ++i) {
            char *eq = strchr(argv[i], '=');
            if (eq)
                *eq = '\0';
            if (!valid_identifier(argv[i])) {
                fprintf(stderr, "voish: local: `%s': not a valid identifier\n", argv[i]);
                status = 1;
            } else {
                if (voish_var_record_local(argv[i]) == -1) {
                    perror("local");
                    status = 1;
                } else if (eq) {
                    setenv(argv[i], eq + 1, 1);
                }
            }
            if (eq)
                *eq = '=';
        }
        return status;
    }
    if (!strcmp(n, "set")) {
        if (argc > 1 && !strcmp(argv[1], "--")) {
            voish_set_positional_params(argc - 2, argv + 2);
            return 0;
        }
        if (argc == 1) {
            for (char **e = environ; *e; ++e)
                puts(*e);
            return 0;
        }
        int bad = 0;
        for (int i = 1; i < argc; ++i) {
            const char *a = argv[i];
            if (a[0] != '-' && a[0] != '+') {
                voish_set_positional_params(argc - i, &argv[i]);
                return bad ? 2 : 0;
            }
            int on = a[0] == '-';
            if (!strcmp(a + 1, "o")) {
                if (i + 1 >= argc) {
                    printf("pipefail\t%s\n", voish_opt_pipefail ? "on" : "off");
                    printf("errexit\t%s\n", voish_opt_errexit ? "on" : "off");
                    printf("nounset\t%s\n", voish_opt_nounset ? "on" : "off");
                    printf("xtrace\t%s\n", voish_opt_xtrace ? "on" : "off");
                    continue;
                }
                const char *opt = argv[++i];
                if (!strcmp(opt, "pipefail")) voish_opt_pipefail = on;
                else if (!strcmp(opt, "errexit")) voish_opt_errexit = on;
                else if (!strcmp(opt, "nounset")) voish_opt_nounset = on;
                else if (!strcmp(opt, "xtrace")) voish_opt_xtrace = on;
                else {
                    fprintf(stderr, "voish: set: %s: invalid option name\n", opt);
                    bad = 1;
                }
                continue;
            }
            for (const char *f = a + 1; *f; ++f) {
                if (*f == 'e') voish_opt_errexit = on;
                else if (*f == 'u') voish_opt_nounset = on;
                else if (*f == 'x') voish_opt_xtrace = on;
                else {
                    fprintf(stderr, "voish: set: -%c: invalid option\n", *f);
                    bad = 1;
                }
            }
        }
        return bad ? 2 : 0;
    }
    if (!strcmp(n, "shift")) {
        int nshift = 1;
        if (argc > 1) {
            char *end = NULL;
            long v = strtol(argv[1], &end, 10);
            if (!argv[1][0] || !end || *end || v < 0) {
                fprintf(stderr, "voish: shift: %s: numeric argument required\n", argv[1]);
                return 1;
            }
            nshift = (int)v;
        }
        if (nshift > voish_script_argc - 1)
            return 1;
        voish_set_positional_params(voish_script_argc - 1 - nshift,
                                    voish_script_argv + 1 + nshift);
        return 0;
    }
    if (!strcmp(n, "eval")) {
        size_t len = 0;
        for (int i = 1; i < argc; ++i)
            len += strlen(argv[i]) + 1;
        char *joined = malloc(len + 1);
        if (!joined)
            return 1;
        joined[0] = '\0';
        for (int i = 1; i < argc; ++i) {
            if (i > 1)
                strcat(joined, " ");
            strcat(joined, argv[i]);
        }
        int st = shell_run_string(joined, history, should_exit);
        free(joined);
        return st;
    }
    if (!strcmp(n, "hash")) {
        return 0;
    }
    if (!strcmp(n, "break") || !strcmp(n, "continue")) {
        char *end = NULL;
        long levels = argc > 1 ? strtol(argv[1], &end, 10) : 1;
        if (argc > 2 || levels <= 0 || (argc > 1 && (!*argv[1] || *end))) {
            fprintf(stderr, "voish: %s: positive loop count required\n", n);
            return 1;
        }
        if (!voish_loop_depth) {
            fprintf(stderr, "voish: %s: only meaningful in a loop\n", n);
            return 0;
        }
        if (levels > voish_loop_depth) levels = voish_loop_depth;
        if (!strcmp(n, "break")) voish_loop_break = (int)levels;
        else voish_loop_continue = (int)levels;
        return 0;
    }
    if (!strcmp(n, "read")) {
        return run_read(argc, argv);
    }
    if (!strcmp(n, "trap")) {
        if (argc < 2)
            return 0;
        const char *sig = argv[argc - 1];
        if (!strcmp(sig, "EXIT") || !strcmp(sig, "0")) {
            free(exit_trap_cmd);
            exit_trap_cmd = NULL;
            if (strcmp(argv[1], "-") && argv[1][0] != '\0')
                exit_trap_cmd = strdup(argv[1]);
            return 0;
        }
        fprintf(stderr, "voish: trap: signal '%s' is unsupported\n", sig);
        return 1;
    }
    if (!strcmp(n, "time")) {
        if (argc < 2)
            return 0;
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        Pipeline pl;
        memset(&pl, 0, sizeof(pl));
        pl.count = 1;
        for (int i = 1; i < argc && pl.commands[0].argc < VOISH_MAX_ARGS - 1; ++i)
            pl.commands[0].argv[pl.commands[0].argc++] = argv[i];
        pl.commands[0].argv[pl.commands[0].argc] = NULL;
        int st = execute_pipeline(&pl, history);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double real = (double)(t1.tv_sec - t0.tv_sec) +
                      (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
        fprintf(stderr, "\nreal\t%.3fs\n", real);
        return st;
    }
    if (!strcmp(n, "getopts")) {
        if (argc < 3) {
            fprintf(stderr, "voish: getopts: usage: getopts optstring name [args]\n");
            return 2;
        }
        static int opt_idx = 1;
        static int opt_pos = 0;
        const char *env_optind = getenv("OPTIND");
        if (!env_optind) {
            opt_idx = 1;
            opt_pos = 0;
        } else {
            int v = atoi(env_optind);
            if (v > 0 && v != opt_idx) {
                opt_idx = v;
                opt_pos = 0;
            }
        }
        if (opt_idx >= voish_script_argc) {
            return 1;
        }
        const char *arg = voish_script_argv[opt_idx];
        if (!arg || arg[0] != '-' || arg[1] == '\0') {
            return 1;
        }
        if (!strcmp(arg, "--")) {
            ++opt_idx;
            return 1;
        }
        if (opt_pos == 0)
            opt_pos = 1;
        char c = arg[opt_pos];
        const char *found = c ? strchr(argv[1], c) : NULL;
        ++opt_pos;
        const char *optarg_val = NULL;
        char nameval[2] = {c, '\0'};
        if (!found) {
            nameval[0] = '?';
            if (argv[1][0] == ':')
                setenv("OPTARG", nameval, 1);
            else
                unsetenv("OPTARG");
        } else if (found[1] == ':') {
            if (arg[opt_pos]) {
                optarg_val = arg + opt_pos;
                ++opt_idx;
                opt_pos = 0;
            } else if (opt_idx + 1 < voish_script_argc) {
                optarg_val = voish_script_argv[opt_idx + 1];
                opt_idx += 2;
                opt_pos = 0;
            } else {
                nameval[0] = argv[1][0] == ':' ? ':' : '?';
                unsetenv("OPTARG");
                ++opt_idx;
                opt_pos = 0;
            }
            if (optarg_val)
                setenv("OPTARG", optarg_val, 1);
        }
        if (opt_pos > 0 && arg[opt_pos] == '\0') {
            ++opt_idx;
            opt_pos = 0;
        }
        char idxbuf[16];
        snprintf(idxbuf, sizeof(idxbuf), "%d", opt_idx);
        setenv("OPTIND", idxbuf, 1);
        setenv(argv[2], nameval, 1);
        return 0;
    }
    if (!strcmp(n, "exec")) {
        if (argc == 1)
            return 0;
        terminal_restore_tty();
        voish_execvp(argv[1], &argv[1]);
        int exec_errno = errno;
        perror(argv[1]);
        if (!voish_interactive) *should_exit = 1;
        return exec_errno == ENOENT ? 127 : 126;
    }

    if (!strcmp(n, "cd")) {
        const char *target = NULL;
        int print_dir = 0;

        if (argc == 1) {
            target = getenv("HOME");
            if (!target) {
                fprintf(stderr, "voish: cd: HOME not set\n");
                return 1;
            }
        } else if (argc > 2) {
            fprintf(stderr, "voish: cd: too many arguments\n");
            return 1;
        } else if (!strcmp(argv[1], "-")) {
            target = getenv("OLDPWD");
            if (!target) {
                fprintf(stderr, "voish: cd: OLDPWD not set\n");
                return 1;
            }
            print_dir = 1;
        } else {
            target = argv[1];
        }

        char old_cwd[4096];
        const char *cur_pwd = getenv("PWD");
        if (cur_pwd && voish_pwd_is_valid(cur_pwd)) {
            snprintf(old_cwd, sizeof(old_cwd), "%s", cur_pwd);
        } else if (!getcwd(old_cwd, sizeof(old_cwd))) {
            old_cwd[0] = '\0';
        }

        if (chdir(target) == -1) {
            perror("voish: cd");
            return 1;
        }

        if (old_cwd[0] != '\0')
            setenv("OLDPWD", old_cwd, 1);

        char new_cwd[4096];
        if (getcwd(new_cwd, sizeof(new_cwd))) {
            setenv("PWD", new_cwd, 1);
            if (print_dir)
                puts(new_cwd);
        } else if (print_dir) {
            puts(target);
        }
        return 0;
    }

    if (!strcmp(n, "pwd")) {
        int physical = 0;
        for (int i = 1; i < argc; ++i) {
            if (!strcmp(argv[i], "-P")) physical = 1;
            else if (!strcmp(argv[i], "-L")) physical = 0;
        }
        if (!physical) {
            const char *pwd = getenv("PWD");
            if (pwd && voish_pwd_is_valid(pwd)) {
                puts(pwd);
                return 0;
            }
        }
        char cwd[4096];
        if (!getcwd(cwd, sizeof(cwd))) {
            perror("pwd");
            return 1;
        }
        puts(cwd);
        return 0;
    }

    if (!strcmp(n, "echo")) {
        int no_newline = 0;
        int interpret_escapes = 0;
        int i = 1;

        while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
            int valid = 1;
            for (const char *f = argv[i] + 1; *f; ++f) {
                if (*f != 'n' && *f != 'e' && *f != 'E') {
                    valid = 0;
                    break;
                }
            }
            if (!valid)
                break;
            for (const char *f = argv[i] + 1; *f; ++f) {
                if (*f == 'n') no_newline = 1;
                else if (*f == 'e') interpret_escapes = 1;
                else if (*f == 'E') interpret_escapes = 0;
            }
            ++i;
        }

        int stop = 0;
        for (int first = 1; i < argc && !stop; ++i, first = 0) {
            if (!first)
                putchar(' ');
            if (interpret_escapes)
                print_escaped_str(argv[i], &stop);
            else
                fputs(argv[i], stdout);
        }
        if (!no_newline && !stop)
            putchar('\n');
        return 0;
    }

    if (!strcmp(n, "printf")) {
        return run_printf(argc, argv);
    }

    if (!strcmp(n, "history")) {
        if (argc > 1 && !strcmp(argv[1], "-c")) {
            history_clear(history);
            return 0;
        }
        history_print(history);
        return 0;
    }

    if (!strcmp(n, "export")) {
        if (argc == 1) {
            for (char **e = environ; *e; ++e)
                printf("export %s\n", *e);
            return 0;
        }
        int status = 0;
        int first = 1, exported = 1;
        if (first < argc && !strcmp(argv[first], "-n")) { exported = 0; ++first; }
        if (first < argc && !strcmp(argv[first], "--")) ++first;
        for (int i = first; i < argc; ++i) {
            char *eq = strchr(argv[i], '=');
            if (!eq) {
                if (!valid_identifier(argv[i])) {
                    fprintf(stderr, "voish: export: `%s': not a valid identifier\n", argv[i]);
                    status = 1;
                    continue;
                }
                if (voish_export_var(argv[i], exported) == -1) {
                    perror("export");
                    status = 1;
                }
                continue;
            }
            *eq = '\0';
            if (!valid_identifier(argv[i])) {
                fprintf(stderr, "voish: export: `%s': not a valid identifier\n", argv[i]);
                *eq = '=';
                status = 1;
                continue;
            }
            if (setenv(argv[i], eq + 1, 1) == -1) {
                perror("export");
                status = 1;
            }
            if (voish_export_var(argv[i], exported) == -1) status = 1;
            *eq = '=';
        }
        return status;
    }

    if (!strcmp(n, "unset")) {
        int status = 0;
        int i = 1;
        if (i < argc && !strcmp(argv[i], "-f")) {
            for (++i; i < argc; ++i) {
                if (shell_undef_function(argv[i]) == -1) {
                    fprintf(stderr, "voish: unset: %s: no such function\n", argv[i]);
                    status = 1;
                }
            }
            return status;
        }
        if (i < argc && !strcmp(argv[i], "-v"))
            ++i;
        for (; i < argc; ++i) {
            if (!valid_identifier(argv[i])) {
                fprintf(stderr, "voish: unset: `%s': not a valid identifier\n", argv[i]);
                status = 1;
                continue;
            }
            if (unsetenv(argv[i]) == -1) {
                perror("unset");
                status = 1;
            }
        }
        return status;
    }

    if (!strcmp(n, "clear")) {
        fputs("\033[2J\033[H", stdout);
        fflush(stdout);
        return 0;
    }

    if (!strcmp(n, "true") || !strcmp(n, ":"))
        return 0;

    if (!strcmp(n, "false"))
        return 1;

    if (!strcmp(n, "type")) {
        if (argc == 1)
            return 0;
        int status = 0;
        const char *path_env = getenv("PATH");
        for (int i = 1; i < argc; ++i) {
            const char *al = alias_lookup(argv[i]);
            char resolved[4096];
            if (al) {
                printf("%s is an alias for `%s'\n", argv[i], al);
            } else if (builtin_is_builtin(argv[i])) {
                printf("%s is a shell builtin\n", argv[i]);
            } else if (resolve_in_path(argv[i], path_env, resolved, sizeof(resolved))) {
                printf("%s is %s\n", argv[i], resolved);
            } else {
                fprintf(stderr, "voish: type: %s: not found\n", argv[i]);
                status = 1;
            }
        }
        return status;
    }

    if (!strcmp(n, "command")) {
        int use_default_path = 0;
        int verify_only = 0;
        int i = 1;

        while (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
            if (!strcmp(argv[i], "--")) {
                ++i;
                break;
            }
            int valid = 1;
            for (const char *f = argv[i] + 1; *f; ++f) {
                if (*f != 'p' && *f != 'v' && *f != 'V') {
                    valid = 0;
                    break;
                }
            }
            if (!valid)
                break;
            for (const char *f = argv[i] + 1; *f; ++f) {
                if (*f == 'p') use_default_path = 1;
                else if (*f == 'v' || *f == 'V') verify_only = 1;
            }
            ++i;
        }

        if (i >= argc)
            return 0;

        const char *path_env = use_default_path
            ? "/usr/local/bin:/usr/bin:/bin"
            : getenv("PATH");

        if (verify_only) {
            int status = 0;
            for (; i < argc; ++i) {
                char resolved[4096];
                if (builtin_is_builtin(argv[i]) || shell_has_function(argv[i])) {
                    puts(argv[i]);
                } else if (resolve_in_path(argv[i], path_env, resolved, sizeof(resolved))) {
                    puts(resolved);
                } else {
                    status = 127;
                }
            }
            return status;
        }

        if (builtin_is_builtin(argv[i])) {
            int sub_handled = 0;
            return builtin_run(argc - i, &argv[i], history, should_exit, &sub_handled);
        }

        Pipeline pl;
        memset(&pl, 0, sizeof(pl));
        pl.count = 1;
        for (int j = i; j < argc && pl.commands[0].argc < VOISH_MAX_ARGS - 1; ++j)
            pl.commands[0].argv[pl.commands[0].argc++] = argv[j];
        pl.commands[0].argv[pl.commands[0].argc] = NULL;

        if (use_default_path) {
            const char *old_path = getenv("PATH");
            char *saved_path = old_path ? strdup(old_path) : NULL;
            setenv("PATH", path_env, 1);
            int st = execute_pipeline(&pl, history);
            if (saved_path) {
                setenv("PATH", saved_path, 1);
                free(saved_path);
            } else {
                unsetenv("PATH");
            }
            return st;
        }
        return execute_pipeline(&pl, history);
    }

    if (!strcmp(n, "alias")) {
        if (argc == 1) {
            for (int i = 0; i < alias_count; ++i)
                printf("alias %s='%s'\n", aliases[i].name, aliases[i].value);
            return 0;
        }
        int status = 0;
        for (int i = 1; i < argc; ++i) {
            char *eq = strchr(argv[i], '=');
            if (!eq) {
                const char *val = alias_lookup(argv[i]);
                if (val) {
                    printf("alias %s='%s'\n", argv[i], val);
                } else {
                    fprintf(stderr, "voish: alias: %s: not found\n", argv[i]);
                    status = 1;
                }
            } else {
                *eq = '\0';
                if (alias_set(argv[i], eq + 1) == -1)
                    status = 1;
                *eq = '=';
            }
        }
        return status;
    }

    if (!strcmp(n, "unalias")) {
        if (argc < 2) {
            fprintf(stderr, "voish: unalias: usage: unalias [-a] name [name ...]\n");
            return 2;
        }
        if (!strcmp(argv[1], "-a")) {
            alias_destroy();
            return 0;
        }
        int status = 0;
        for (int i = 1; i < argc; ++i) {
            if (alias_remove(argv[i]) == -1) {
                fprintf(stderr, "voish: unalias: %s: not found\n", argv[i]);
                status = 1;
            }
        }
        return status;
    }

    if (!strcmp(n, "source") || !strcmp(n, ".")) {
        if (argc < 2) {
            fprintf(stderr, "voish: %s: filename argument required\n", n);
            return 2;
        }
        char resolved[4096];
        const char *target = argv[1];
        if (!strchr(target, '/')) {
            const char *path_env = getenv("PATH");
            if (path_env && *path_env) {
                const char *p = path_env;
                while (*p) {
                    const char *colon = strchr(p, ':');
                    size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
                    int r = dlen == 0
                        ? snprintf(resolved, sizeof(resolved), "./%s", target)
                        : snprintf(resolved, sizeof(resolved), "%.*s/%s",
                                   (int)dlen, p, target);
                    if (r > 0 && (size_t)r < sizeof(resolved) &&
                        access(resolved, R_OK) == 0) {
                        target = resolved;
                        break;
                    }
                    if (!colon)
                        break;
                    p = colon + 1;
                }
            }
        }
        int saved_argc = voish_script_argc;
        char **saved_argv = voish_script_argv;
        int saved_owned = voish_script_argv_owned;
        if (argc > 2) {
            voish_script_argv_owned = 0;
            voish_set_positional_params(argc - 2, argv + 2);
        }
        ++voish_source_depth;
        int st = shell_run_file(target, history, should_exit);
        --voish_source_depth;
        if (voish_returning) {
            st = voish_return_status;
            voish_returning = 0;
        }
        if (argc > 2) {
            voish_free_positional_params();
            voish_script_argc = saved_argc;
            voish_script_argv = saved_argv;
            voish_script_argv_owned = saved_owned;
        }
        return st;
    }

    if (!strcmp(n, "wait")) {
        int status = 0;
        if (argc == 1) return jobs_wait(-1);
        for (int i = 1; i < argc; ++i) {
            char *end;
            long pid = strtol(argv[i], &end, 10);
            if (*argv[i] == '%' ) {
                VoishJob *job = NULL;
                if (parse_job_spec(argv[i], &job) != 0) return 127;
                pid = job->pgid;
            } else if (!*argv[i] || *end || pid <= 0) {
                fprintf(stderr, "voish: wait: invalid pid: %s\n", argv[i]);
                return 1;
            }
            status = jobs_wait((pid_t)pid);
        }
        voish_last_status = status;
        return status;
    }

    if (!strcmp(n, "jobs")) {
        jobs_reap();
        jobs_print();
        return 0;
    }

    if (!strcmp(n, "fg")) {
        VoishJob *job = NULL;
        if (parse_job_spec(argc > 1 ? argv[1] : NULL, &job) == -1) {
            fprintf(stderr, "voish: fg: no such job\n");
            return 1;
        }
        return jobs_foreground(job, 1);
    }

    if (!strcmp(n, "bg")) {
        VoishJob *job = NULL;
        if (parse_job_spec(argc > 1 ? argv[1] : NULL, &job) == -1) {
            fprintf(stderr, "voish: bg: no such job\n");
            return 1;
        }
        return jobs_background(job, 1);
    }

    *handled = 0;
    return 0;
}
