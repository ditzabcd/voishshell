#define _POSIX_C_SOURCE 200809L
#include "voish.h"

#include <ctype.h>
#include <errno.h>
#include <fnmatch.h>
#include <glob.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int expand_raw_word(const char *raw, char **out_words, int *out_count,
                           int max_words, int nosplit);
static int scan_arith_subst(const char **p);

static int is_delim(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == '|' || c == ';' || c == '&' || c == '<' || c == '>' ||
           c == '(' || c == ')';
}

static int push_char(char *b, size_t *n, char c)
{
    if (*n >= VOISH_MAX_INPUT - 1)
        return -1;
    b[(*n)++] = c;
    return 0;
}

static int push_str(char *b, size_t *n, const char *s)
{
    if (!s)
        return 0;
    for (size_t i = 0; s[i]; ++i) {
        if (push_char(b, n, s[i]) == -1)
            return -1;
    }
    return 0;
}

static int is_ifs_char(char c, const char *ifs)
{
    for (const char *p = ifs; *p; ++p) {
        if (*p == c)
            return 1;
    }
    return 0;
}

static int is_ifs_whitespace(char c, const char *ifs)
{
    return (c == ' ' || c == '\t' || c == '\n') && is_ifs_char(c, ifs);
}

static int token_list_push(TokenList *list, TokenType type, char *value, int quoted)
{
    if (list->count >= list->capacity) {
        int ncap = list->capacity ? list->capacity * 2 : 64;
        Token *nitems = realloc(list->items, (size_t)ncap * sizeof(Token));
        if (!nitems)
            return -1;
        list->items = nitems;
        list->capacity = ncap;
    }
    list->items[list->count].type = type;
    list->items[list->count].value = value;
    list->items[list->count].quoted = quoted;
    list->count++;
    return 0;
}

void free_token_list(TokenList *list)
{
    if (!list)
        return;
    for (int i = 0; i < list->count; ++i) {
        free(list->items[i].value);
        list->items[i].value = NULL;
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

int token_list_splice(TokenList *list, int pos, const TokenList *sub)
{
    if (!sub || sub->count <= 0)
        return 0;
    int needed = list->count - 1 + sub->count;
    if (needed > list->capacity) {
        int ncap = list->capacity ? list->capacity : 64;
        while (ncap < needed)
            ncap *= 2;
        Token *nitems = realloc(list->items, (size_t)ncap * sizeof(Token));
        if (!nitems)
            return -1;
        list->items = nitems;
        list->capacity = ncap;
    }
    free(list->items[pos].value);
    memmove(&list->items[pos + sub->count], &list->items[pos + 1],
            (size_t)(list->count - pos - 1) * sizeof(Token));
    memcpy(&list->items[pos], sub->items, (size_t)sub->count * sizeof(Token));
    list->count = needed;
    return 0;
}

/* '#' starts a comment only at the beginning of a word. */
static int is_comment_start(const char *p, const char *start)
{
    if (p == start)
        return 1;
    char prev = p[-1];
    return prev == ' ' || prev == '\t' || prev == '\n' || prev == '\r' ||
           prev == ';' || prev == '|' || prev == '&' || prev == '(';
}

/* Scan balanced $(...) starting at *p == '(' (just after '$'). Advances *p past ')'. */
static int scan_cmd_subst(const char **p)
{
    int depth = 1;
    /* One quote state per nesting level: `"$(echo "$(echo x)")"` must track
     * the outer double quote and the inner one independently. */
    char quote[64];
    quote[0] = 0;
    ++(*p); /* skip '(' */
    const char *start = *p;

    while (**p && depth > 0) {
        char c = **p;
        char q = quote[depth - 1];
        if (c == '\\' && q != '\'') {
            if (!(*p)[1])
                return -1;
            *p += 2;
            continue;
        }
        if (c == '\'' || c == '"') {
            if (!q)
                quote[depth - 1] = c;
            else if (q == c)
                quote[depth - 1] = 0;
            ++(*p);
            continue;
        }
        if (q != '\'') {
            if (c == '$' && (*p)[1] == '(') {
                if (depth >= 64)
                    return -1;
                quote[depth] = 0;
                ++depth;
                *p += 2;
                continue;
            }
            if (!q && c == '#' && is_comment_start(*p, start)) {
                while (**p && **p != '\n')
                    ++(*p);
                continue;
            }
            if (!q && c == '(') {
                if (depth >= 64)
                    return -1;
                quote[depth] = 0;
                ++depth;
                ++(*p);
                continue;
            }
            if (!q && c == ')') {
                --depth;
                ++(*p);
                continue;
            }
        }
        ++(*p);
    }
    return (depth == 0) ? 0 : -1;
}

/* Scan balanced `...` starting at *p == '`'. Advances *p past closing '`'. */
static int scan_backtick(const char **p)
{
    ++(*p); /* skip opening '`' */
    while (**p) {
        if (**p == '\\') {
            if (!(*p)[1])
                return -1;
            *p += 2;
            continue;
        }
        if (**p == '`') {
            ++(*p);
            return 0;
        }
        ++(*p);
    }
    return -1;
}

static int tokenize_input(const char *line, TokenList *list, int report)
{
    memset(list, 0, sizeof(*list));
    const char *p = line;
    struct { char delimiter[256]; int index, strip; } pending[VOISH_MAX_REDIRS];
    int pending_count = 0;

    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r')
            ++p;
        if (!*p)
            break;

        if (*p == '\n' && pending_count) {
            ++p;
            for (int i = 0; i < pending_count; ++i) {
                char *body = NULL; size_t length = 0, capacity = 0;
                int found = 0;
                while (*p) {
                    const char *end = strchr(p, '\n');
                    if (!end) end = p + strlen(p);
                    const char *start = p;
                    if (pending[i].strip) while (start < end && *start == '\t') ++start;
                    if ((size_t)(end - start) == strlen(pending[i].delimiter) &&
                        !memcmp(start, pending[i].delimiter, (size_t)(end - start))) {
                        p = *end ? end + 1 : end;
                        found = 1; break;
                    }
                    size_t n = (size_t)(end - start) + (*end == '\n');
                    if (length + n + 1 > capacity) {
                        capacity = (length + n + 1) * 2;
                        char *next = realloc(body, capacity);
                        if (!next) { free(body); goto heredoc_error; }
                        body = next;
                    }
                    memcpy(body + length, start, n); length += n; body[length] = '\0';
                    p = *end ? end + 1 : end;
                }
                if (!found) { free(body); goto heredoc_error; }
                list->items[pending[i].index].value = body ? body : strdup("");
                if (!list->items[pending[i].index].value) goto heredoc_error;
            }
            pending_count = 0;
            if (token_list_push(list, TOK_NEWLINE, NULL, 0) != 0) goto heredoc_error;
            continue;
        }

        if (*p == '\\' && p[1] == '\n') {
            p += 2;
            continue;
        }

        if (*p == '#') {
            while (*p && *p != '\n')
                ++p;
            continue;
        }

        TokenType ttype = TOK_WORD;
        char *tval = NULL;
        int tquoted = 0;

        if (*p == '&' && p[1] == '&') {
            ttype = TOK_AND;
            p += 2;
        } else if (*p == '|' && p[1] == '|') {
            ttype = TOK_OR;
            p += 2;
        } else if (*p == '|') {
            ttype = TOK_PIPE;
            ++p;
        } else if (*p == ';' && p[1] == ';' && p[2] == '&') {
            ttype = TOK_DSEMI_AMP;
            p += 3;
        } else if (*p == ';' && p[1] == ';') {
            ttype = TOK_DSEMI;
            p += 2;
        } else if (*p == ';' && p[1] == '&') {
            ttype = TOK_SEMI_AMP;
            p += 2;
        } else if (*p == ';') {
            ttype = TOK_SEMI;
            ++p;
        } else if (*p == '\n') {
            ttype = TOK_NEWLINE;
            ++p;
        } else if (*p == '<' && p[1] == '<' && p[2] == '<') {
            ttype = TOK_HERESTRING;
            p += 3;
        } else if (*p == '<' && p[1] == '<') {
            if (pending_count >= VOISH_MAX_REDIRS) goto heredoc_error;
            p += 2;
            int strip = *p == '-';
            if (strip) ++p;
            while (*p == ' ' || *p == '\t') ++p;
            char delimiter[256], quote = 0;
            size_t length = 0;
            int quoted = 0;
            while (*p && (quote || !is_delim(*p))) {
                char c = *p++;
                if (c == '\\' && quote != '\'' && *p) { quoted = 1; c = *p++; }
                else if (c == '\'' || c == '"') {
                    if (!quote) { quote = c; quoted = 1; continue; }
                    if (quote == c) { quote = 0; continue; }
                }
                if (length + 1 >= sizeof(delimiter)) goto heredoc_error;
                delimiter[length++] = c;
            }
            if (quote || (!length && !quoted)) goto heredoc_error;
            delimiter[length] = '\0';
            if (token_list_push(list, quoted ? TOK_HEREDOC_LITERAL : TOK_HEREDOC, NULL, 0) != 0)
                goto heredoc_error;
            pending[pending_count].index = list->count;
            pending[pending_count].strip = strip;
            strcpy(pending[pending_count++].delimiter, delimiter);
            if (token_list_push(list, TOK_WORD, NULL, 1) != 0) goto heredoc_error;
            continue;
        } else if (*p == '(') {
            ttype = TOK_LPAREN;
            ++p;
        } else if (*p == ')') {
            ttype = TOK_RPAREN;
            ++p;
        } else if (*p == '&' && p[1] == '>' && p[2] == '>') {
            ttype = TOK_BOTH_APPEND;
            p += 3;
        } else if (*p == '&' && p[1] == '>') {
            ttype = TOK_BOTH_OUT;
            p += 2;
        } else if (*p == '&') {
            ttype = TOK_BACKGROUND;
            ++p;
        } else if (*p == '0' && p[1] == '<') {
            ttype = TOK_IN;
            p += 2;
        } else if (*p == '<') {
            ttype = TOK_IN;
            ++p;
        } else if (*p == '2' && p[1] == '>' && p[2] == '&' && p[3] == '1' &&
                   (p[4] == '\0' || is_delim(p[4]))) {
            ttype = TOK_ERR_TO_OUT;
            p += 4;
        } else if (*p == '1' && p[1] == '>' && p[2] == '&' && p[3] == '2' &&
                   (p[4] == '\0' || is_delim(p[4]))) {
            ttype = TOK_OUT_TO_ERR;
            p += 4;
        } else if (*p == '>' && p[1] == '&' && p[2] == '2' &&
                   (p[3] == '\0' || is_delim(p[3]))) {
            ttype = TOK_OUT_TO_ERR;
            p += 3;
        } else if (*p == '2' && p[1] == '>' && p[2] == '>') {
            ttype = TOK_ERR_APPEND;
            p += 3;
        } else if (*p == '2' && p[1] == '>') {
            ttype = TOK_ERR_OUT;
            p += 2;
        } else if (*p == '1' && p[1] == '>' && p[2] == '>') {
            ttype = TOK_APPEND;
            p += 3;
        } else if (*p == '1' && p[1] == '>') {
            ttype = TOK_OUT;
            p += 2;
        } else if (*p == '>' && p[1] == '>') {
            ttype = TOK_APPEND;
            p += 2;
        } else if (*p == '>') {
            ttype = TOK_OUT;
            ++p;
        } else {
            const char *start = p;
            char quote = 0;
            int ansi_quote = 0;

            while (*p) {
                char c = *p;
                if (!quote && is_delim(c))
                    break;

                if (c == '\\' && (quote != '\'' || ansi_quote)) {
                    if (!p[1]) {
                        if (report) fprintf(stderr, "voish: syntax error: trailing backslash\n");
                        free_token_list(list);
                        return -1;
                    }
                    tquoted = 1;
                    p += 2;
                    continue;
                }
                if (c == '\'' || c == '"') {
                    tquoted = 1;
                    if (!quote) {
                        quote = c;
                        ansi_quote = c == '\'' && p > start && p[-1] == '$';
                    } else if (quote == c) {
                        quote = 0;
                        ansi_quote = 0;
                    }
                    ++p;
                    continue;
                }
                if (c == '$' && p[1] == '{' && quote != '\'') {
                    /* Braces hold one word even when they contain spaces. */
                    int bd = 0;
                    p += 2;
                    while (*p) {
                        if (*p == '\\' && p[1]) {
                            p += 2;
                            continue;
                        }
                        if (*p == '{') {
                            ++bd;
                        } else if (*p == '}') {
                            if (bd == 0) {
                                ++p;
                                break;
                            }
                            --bd;
                        }
                        ++p;
                    }
                    continue;
                }
                if (c == '$' && p[1] == '(' && quote != '\'') {
                    ++p;
                    if (p[1] == '(') {
                        if (scan_arith_subst(&p) == -1) {
                            if (report) fprintf(stderr, "voish: syntax error: unclosed arithmetic expansion\n");
                            free_token_list(list);
                            return -1;
                        }
                    } else if (scan_cmd_subst(&p) == -1) {
                        if (report) fprintf(stderr, "voish: syntax error: unclosed command substitution\n");
                        free_token_list(list);
                        return -1;
                    }
                    continue;
                }
                if (c == '`' && quote != '\'') {
                    if (scan_backtick(&p) == -1) {
                        if (report) fprintf(stderr, "voish: syntax error: unclosed backtick\n");
                        free_token_list(list);
                        return -1;
                    }
                    continue;
                }
                ++p;
            }

            if (quote || p == start) {
                if (report) fprintf(stderr, "voish: syntax error: unmatched quote\n");
                free_token_list(list);
                return -1;
            }

            size_t len = (size_t)(p - start);
            tval = malloc(len + 1);
            if (!tval) {
                free_token_list(list);
                return -1;
            }
            memcpy(tval, start, len);
            tval[len] = '\0';
            ttype = TOK_WORD;
        }

        if (token_list_push(list, ttype, tval, tquoted) == -1) {
            free(tval);
            free_token_list(list);
            return -1;
        }
    }
    if (pending_count) goto heredoc_error;
    return list->count;
heredoc_error:
    if (report) fprintf(stderr, "voish: syntax error: invalid or unfinished heredoc\n");
    free_token_list(list);
    return -1;
}

int tokenize_line(const char *line, TokenList *list)
{
    return tokenize_input(line, list, 1);
}

static int eval_command_subst(const char *cmd_str, char *out, size_t out_size)
{
    if (!out_size)
        return -1;
    out[0] = '\0';

    fflush(stdout);
    fflush(stderr);

    int pfd[2];
    if (pipe(pfd) == -1) {
        perror("pipe");
        return -1;
    }

    pid_t pid = fork();
    if (pid == -1) {
        perror("fork");
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }

    if (pid == 0) {
        close(pfd[0]);
        if (dup2(pfd[1], STDOUT_FILENO) == -1)
            _exit(126);
        close(pfd[1]);

        voish_interactive = 0;
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);

        VoishHistory dummy;
        memset(&dummy, 0, sizeof(dummy));
        int should_exit = 0;
        int st = shell_run_string(cmd_str, &dummy, &should_exit);
        fflush(stdout);
        fflush(stderr);
        _exit(st);
    }

    close(pfd[1]);
    size_t total = 0;
    int overflow = 0;
    for (;;) {
        if (total + 1 >= out_size) {
            char drain[512];
            ssize_t r = read(pfd[0], drain, sizeof(drain));
            if (r > 0) {
                overflow = 1;
                continue;
            }
            if (r == -1 && errno == EINTR)
                continue;
            break;
        }
        ssize_t r = read(pfd[0], out + total, out_size - 1 - total);
        if (r > 0) {
            total += (size_t)r;
        } else if (r == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    close(pfd[0]);
    out[total] = '\0';

    int wst = 0;
    while (waitpid(pid, &wst, 0) == -1) {
        if (errno != EINTR)
            break;
    }
    if (WIFEXITED(wst))
        voish_cmdsub_status = WEXITSTATUS(wst);
    else if (WIFSIGNALED(wst))
        voish_cmdsub_status = 128 + WTERMSIG(wst);
    voish_last_status = voish_cmdsub_status;

    while (total > 0 && out[total - 1] == '\n')
        out[--total] = '\0';

    if (overflow) {
        fprintf(stderr, "voish: command substitution exceeds word size limit\n");
        return -1;
    }

    return 0;
}

/* Find the end of a $((...)) expression. Returns 0 on success. */
static int scan_arith_subst(const char **p)
{
    const char *q = *p;
    int depth = 0;
    while (*q) {
        if (*q == '(') {
            ++depth;
        } else if (*q == ')') {
            --depth;
            if (depth == 0)
                break;
        }
        ++q;
    }
    if (!*q || depth != 0)
        return -1;
    *p = q + 1;
    return 0;
}

static const char *parameter_value(const char *name, char *special, size_t size)
{
    if (isdigit((unsigned char)*name)) {
        char *end;
        unsigned long index = strtoul(name, &end, 10);
        if (!*end && index < (unsigned long)voish_script_argc) return voish_script_argv[index];
        return NULL;
    }
    if (!name[1]) {
        if (*name == '?') { snprintf(special, size, "%d", voish_last_status); return special; }
        if (*name == '$') { snprintf(special, size, "%ld", (long)voish_main_pid); return special; }
        if (*name == '!') {
            if (!voish_last_bg_pid) return NULL;
            snprintf(special, size, "%ld", (long)voish_last_bg_pid); return special;
        }
        if (*name == '#') { snprintf(special, size, "%d", voish_script_argc - 1); return special; }
    }
    return getenv(name);
}

static int resolve_var_value(const char **p, char *out, size_t out_size,
                             const char **out_ptr)
{
    char name[256];
    char special[64];
    size_t k = 0;

    if (**p == '(') {
        if ((*p)[1] == '(') {
            const char *expr_start = *p + 2;
            if (scan_arith_subst(p) == -1) {
                fprintf(stderr, "voish: bad arithmetic substitution\n");
                return -1;
            }
            const char *expr_end = *p - 2;
            size_t elen = (size_t)(expr_end - expr_start);
            char *raw = malloc(elen + 1);
            if (!raw)
                return -1;
            memcpy(raw, expr_start, elen);
            raw[elen] = '\0';
            char *words[2];
            int wc = 0;
            int rc = expand_raw_word(raw, words, &wc, 2, 1);
            free(raw);
            if (rc == -1)
                return -1;
            int err = 0;
            long long v = 0;
            if (wc == 1) {
                v = voish_eval_arith(words[0], &err);
                free(words[0]);
            } else {
                err = 1;
            }
            if (err) {
                fprintf(stderr, "voish: arithmetic syntax error\n");
                return -1;
            }
            snprintf(out, out_size, "%lld", v);
            *out_ptr = out;
            return 0;
        }
        const char *inner_start = *p + 1;
        if (scan_cmd_subst(p) == -1) {
            fprintf(stderr, "voish: bad command substitution\n");
            return -1;
        }
        size_t inner_len = (size_t)((*p - 1) - inner_start);
        char *inner = malloc(inner_len + 1);
        if (!inner)
            return -1;
        memcpy(inner, inner_start, inner_len);
        inner[inner_len] = '\0';
        int rc = eval_command_subst(inner, out, out_size);
        free(inner);
        if (rc == -1)
            return -1;
        *out_ptr = out;
        return 0;
    }

    if (**p == '?') {
        snprintf(out, out_size, "%d", voish_last_status);
        ++*p;
        *out_ptr = out;
        return 0;
    }
    if (**p == '$') {
        snprintf(out, out_size, "%ld", (long)(voish_main_pid ? voish_main_pid : getpid()));
        ++*p;
        *out_ptr = out;
        return 0;
    }
    if (**p == '!') {
        if (voish_last_bg_pid) snprintf(out, out_size, "%ld", (long)voish_last_bg_pid);
        else out[0] = '\0';
        ++*p;
        *out_ptr = out;
        return 0;
    }
    if (**p == '#') {
        int npos = (voish_script_argc > 1) ? (voish_script_argc - 1) : 0;
        snprintf(out, out_size, "%d", npos);
        ++*p;
        *out_ptr = out;
        return 0;
    }
    if (**p >= '0' && **p <= '9') {
        int idx = **p - '0';
        ++*p;
        if (voish_script_argv && idx < voish_script_argc)
            *out_ptr = voish_script_argv[idx];
        else
            *out_ptr = (idx == 0) ? "voish" : NULL;
        return 0;
    }
    if (**p == '@' || **p == '*') {
        ++*p;
        size_t pos = 0;
        out[0] = '\0';
        if (voish_script_argv && voish_script_argc > 1) {
            for (int i = 1; i < voish_script_argc; ++i) {
                if (i > 1 && pos + 1 < out_size)
                    out[pos++] = ' ';
                size_t sl = strlen(voish_script_argv[i]);
                if (pos + sl >= out_size)
                    sl = out_size - pos - 1;
                memcpy(out + pos, voish_script_argv[i], sl);
                pos += sl;
            }
            out[pos] = '\0';
            *out_ptr = out;
        } else {
            *out_ptr = NULL;
        }
        return 0;
    }

    if (**p == '{') {
        ++*p;
        int len_op = 0;
        if (**p == '#' && (*p)[1] != '}' && (*p)[1] != ':') {
            len_op = 1;
            ++*p;
        }
        if (**p && strchr("?$!#@*", **p)) name[k++] = *(*p)++;
        else while ((isalnum((unsigned char)**p) || **p == '_') && k < sizeof(name) - 1)
            name[k++] = *(*p)++;
        name[k] = '\0';

        if (!k) {
            fprintf(stderr, "voish: bad substitution\n");
            return -1;
        }

        if (len_op) {
            if (**p != '}') {
                fprintf(stderr, "voish: bad substitution\n");
                return -1;
            }
            ++*p;
            const char *v = parameter_value(name, special, sizeof(special));
            snprintf(out, out_size, "%zu", v ? strlen(v) : 0);
            *out_ptr = out;
            return 0;
        }

        /* ${name#pat} ${name##pat} ${name%pat} ${name%%pat} */
        if (**p == '#' || **p == '%') {
            char mode = *(*p)++;
            int longest = 0;
            if (**p == mode) {
                longest = 1;
                ++*p;
            }
            char pat[512];
            size_t pn = 0;
            while (**p && **p != '}') {
                if (**p == '\\' && (*p)[1]) {
                    ++*p;
                    if (pn + 1 < sizeof(pat))
                        pat[pn++] = *(*p)++;
                    else
                        ++*p;
                } else if (pn + 1 < sizeof(pat)) {
                    pat[pn++] = *(*p)++;
                } else {
                    ++*p;
                }
            }
            if (**p != '}') {
                fprintf(stderr, "voish: bad substitution\n");
                return -1;
            }
            ++*p;
            pat[pn] = '\0';
            const char *v = parameter_value(name, special, sizeof(special));
            if (!v)
                v = "";
            size_t vl = strlen(v);
            char *tmp = malloc(vl + 1);
            if (!tmp) return -1;
            if (mode == '#') {
                int start = longest ? (int)vl : 0;
                int end = longest ? -1 : (int)vl + 1;
                int step = longest ? -1 : 1;
                const char *res = v;
                for (int i = start; i != end; i += step) {
                    if (i < 0 || (size_t)i > vl)
                        continue;
                    memcpy(tmp, v, (size_t)i);
                    tmp[i] = '\0';
                    if (fnmatch(pat, tmp, 0) == 0) {
                        res = v + i;
                        break;
                    }
                }
                snprintf(out, out_size, "%s", res);
            } else {
                int cut = (int)vl;
                if (!longest) {
                    for (int i = (int)vl; i >= 0; --i) {
                        if (fnmatch(pat, v + i, 0) == 0) { cut = i; break; }
                    }
                } else {
                    for (int i = 0; i <= (int)vl; ++i) {
                        if (fnmatch(pat, v + i, 0) == 0) { cut = i; break; }
                    }
                }
                snprintf(out, out_size, "%.*s", cut, v);
            }
            free(tmp);
            *out_ptr = out;
            return 0;
        }

        /* ${name/pat/rep} ${name//pat/rep} ${name/#pat/rep} ${name/%pat/rep} */
        if (**p == '/') {
            ++*p;
            int global = 0;
            int anchor_start = 0;
            int anchor_end = 0;
            if (**p == '/') { global = 1; ++*p; }
            else if (**p == '#') { anchor_start = 1; ++*p; }
            else if (**p == '%') { anchor_end = 1; ++*p; }
            char pat[512], rep[512];
            size_t pn = 0, rn = 0;
            while (**p && **p != '/' && **p != '}') {
                if (**p == '\\' && (*p)[1]) {
                    ++*p;
                    if (pn + 1 < sizeof(pat)) pat[pn++] = *(*p)++; else ++*p;
                } else if (pn + 1 < sizeof(pat)) {
                    pat[pn++] = *(*p)++;
                } else {
                    ++*p;
                }
            }
            pat[pn] = '\0';
            if (**p == '/') {
                ++*p;
                while (**p && **p != '}') {
                    if (**p == '\\' && (*p)[1]) {
                        ++*p;
                        if (rn + 1 < sizeof(rep)) rep[rn++] = *(*p)++; else ++*p;
                    } else if (rn + 1 < sizeof(rep)) {
                        rep[rn++] = *(*p)++;
                    } else {
                        ++*p;
                    }
                }
            }
            if (**p != '}') {
                fprintf(stderr, "voish: bad substitution\n");
                return -1;
            }
            ++*p;
            rep[rn] = '\0';
            const char *v = parameter_value(name, special, sizeof(special));
            if (!v)
                v = "";
            size_t vl = strlen(v), pl = strlen(pat);
            size_t pos = 0;
            out[0] = '\0';
            if (anchor_start || anchor_end) {
                char *tmp = malloc(vl + 1);
                if (!tmp) return -1;
                int matched = 0;
                if (anchor_start) {
                    for (size_t i = 0; i <= vl; ++i) {
                        memcpy(tmp, v, i); tmp[i] = '\0';
                        if (fnmatch(pat, tmp, 0) == 0) {
                            snprintf(out, out_size, "%s%s", rep, v + i);
                            matched = 1;
                            break;
                        }
                    }
                } else {
                    for (size_t i = 0; i <= vl; ++i) {
                        strcpy(tmp, v + i);
                        if (fnmatch(pat, tmp, 0) == 0) {
                            snprintf(out, out_size, "%.*s%s", (int)i, v, rep);
                            matched = 1;
                            break;
                        }
                    }
                }
                if (!matched)
                    snprintf(out, out_size, "%s", v);
                free(tmp);
                *out_ptr = out;
                return 0;
            }
            size_t opos = 0;
            int replaced = 0;
            for (;;) {
                const char *hit = (pl && (global || !replaced))
                                      ? strstr(v + pos, pat) : NULL;
                if (!hit) {
                    size_t rem = vl - pos;
                    if (opos + rem >= out_size)
                        rem = out_size > opos + 1 ? out_size - opos - 1 : 0;
                    memcpy(out + opos, v + pos, rem);
                    opos += rem;
                    break;
                }
                size_t off = (size_t)(hit - v);
                size_t chunk = off - pos;
                if (opos + chunk >= out_size)
                    chunk = out_size > opos + 1 ? out_size - opos - 1 : 0;
                memcpy(out + opos, v + pos, chunk);
                opos += chunk;
                size_t add = strlen(rep);
                if (opos + add >= out_size)
                    add = out_size > opos + 1 ? out_size - opos - 1 : 0;
                memcpy(out + opos, rep, add);
                opos += add;
                pos = off + pl;
                replaced = 1;
                if (!global) {
                    size_t rem = vl - pos;
                    if (opos + rem >= out_size)
                        rem = out_size > opos + 1 ? out_size - opos - 1 : 0;
                    memcpy(out + opos, v + pos, rem);
                    opos += rem;
                    break;
                }
                if (pos > vl)
                    break;
                if (pl == 0) {
                    if (pos >= vl)
                        break;
                    if (opos + 1 < out_size)
                        out[opos++] = v[pos];
                    ++pos;
                }
            }
            out[opos < out_size ? opos : out_size - 1] = '\0';
            *out_ptr = out;
            return 0;
        }

        /* ${name:offset} ${name:offset:length} */
        if (**p == ':' && (*p)[1] != '-' && (*p)[1] != '+' && (*p)[1] != '=' && (*p)[1] != '?') {
            ++*p;
            char *endp = NULL;
            long off = strtol(*p, &endp, 10);
            if (endp == *p) {
                fprintf(stderr, "voish: bad substitution\n");
                return -1;
            }
            long len = -1;
            *p = endp;
            if (**p == ':') {
                ++*p;
                len = strtol(*p, &endp, 10);
                if (endp == *p) {
                    fprintf(stderr, "voish: bad substitution\n");
                    return -1;
                }
                *p = endp;
            }
            if (**p != '}') {
                fprintf(stderr, "voish: bad substitution\n");
                return -1;
            }
            ++*p;
            const char *v = parameter_value(name, special, sizeof(special));
            if (!v)
                v = "";
            long vl = (long)strlen(v);
            if (off < 0)
                off += vl;
            if (off < 0)
                off = 0;
            if (off > vl)
                off = vl;
            long avail = vl - off;
            if (len < 0 || len > avail)
                len = avail;
            snprintf(out, out_size, "%.*s", (int)len, v + off);
            *out_ptr = out;
            return 0;
        }

        char mod_colon = 0;
        char mod_op = 0;
        size_t flen = 0;

        if (**p == ':') {
            mod_colon = 1;
            ++*p;
        }
        if (**p == '-' || **p == '+' || **p == '=' || **p == '?') {
            mod_op = *(*p)++;
            int brace_depth = 1;
            while (**p && brace_depth > 0) {
                if (**p == '\\' && (*p)[1]) {
                    ++*p;
                    if (flen + 1 < out_size)
                        out[flen++] = *(*p)++;
                    else
                        ++*p;
                    continue;
                }
                if (**p == '{')
                    ++brace_depth;
                else if (**p == '}') {
                    --brace_depth;
                    if (brace_depth == 0)
                        break;
                }
                if (flen + 1 < out_size)
                    out[flen++] = *(*p)++;
                else
                    ++*p;
            }
        }
        if (**p != '}') {
            fprintf(stderr, "voish: bad substitution\n");
            return -1;
        }
        ++*p;
        out[flen] = '\0';

        const char *v = parameter_value(name, special, sizeof(special));
        int is_set = (v != NULL) && (!mod_colon || *v != '\0');

        /* The default/alternate word is itself expanded: ${x:-$(cmd)}, ${x:-$y}. */
        char word[VOISH_MAX_INPUT];
        const char *wval = out;
        if (mod_op && ((mod_op == '+' && is_set) || (mod_op != '+' && !is_set)) && out[0] != '\0') {
            char *words[2];
            int wc = 0;
            if (expand_raw_word(out, words, &wc, 2, 1) == -1)
                return -1;
            if (wc > 0) {
                snprintf(word, sizeof(word), "%s", words[0]);
                for (int i = 0; i < wc; ++i)
                    free(words[i]);
                wval = word;
            }
        }

        if (mod_op == '-') {
            if (is_set) *out_ptr = v;
            else { if (wval != out) snprintf(out, out_size, "%s", wval); *out_ptr = out; }
        } else if (mod_op == '+') {
            if (is_set) { if (wval != out) snprintf(out, out_size, "%s", wval); *out_ptr = out; }
            else *out_ptr = NULL;
        } else if (mod_op == '=') {
            if (!is_set) {
                setenv(name, wval, 1);
                if (wval != out) snprintf(out, out_size, "%s", wval);
                *out_ptr = out;
            } else {
                *out_ptr = v;
            }
        } else if (mod_op == '?' && !is_set) {
            fprintf(stderr, "voish: %s: %s\n", name, *wval ? wval : "parameter is unset or null");
            voish_unbound_error = 2;
            return -1;
        } else {
            if (!v && voish_opt_nounset) {
                fprintf(stderr, "voish: %s: unbound variable\n", name);
                voish_unbound_error = 1;
                return -1;
            }
            *out_ptr = v;
        }
        if (*out_ptr == special) {
            snprintf(out, out_size, "%s", special);
            *out_ptr = out;
        }
        return 0;
    }

    while ((isalnum((unsigned char)**p) || **p == '_') &&
           k < sizeof(name) - 1) {
        name[k++] = *(*p)++;
    }
    name[k] = '\0';
    if (!k) {
        *out_ptr = "$";
        return 0;
    }

    const char *envval = getenv(name);
    if (!envval && voish_opt_nounset) {
        fprintf(stderr, "voish: %s: unbound variable\n", name);
        voish_unbound_error = 1;
        return -1;
    }
    *out_ptr = envval;
    return 0;
}

static int expand_tilde_prefix(char *b, size_t *n, const char **p)
{
    const char *start = *p + 1;
    const char *end = start;
    while (*end && *end != '/' && *end != '\'' && *end != '"' && *end != '\\')
        ++end;

    if (end == start) {
        const char *home = getenv("HOME");
        *p = end;
        if (!home)
            return push_char(b, n, '~');
        return push_str(b, n, home);
    }

    size_t ulen = (size_t)(end - start);
    if (ulen < 128) {
        char uname[128];
        memcpy(uname, start, ulen);
        uname[ulen] = '\0';
        struct passwd *pw = getpwnam(uname);
        if (pw && pw->pw_dir) {
            *p = end;
            return push_str(b, n, pw->pw_dir);
        }
    }
    return push_char(b, n, *(*p)++);
}

static int emit_word(char *scratch, size_t *n, int *has_quoted,
                     char **out_words, int *out_count, int max_words)
{
    if (*n == 0 && !*has_quoted)
        return 0;
    if (*out_count >= max_words)
        return -1;

    scratch[*n] = '\0';

    if (strpbrk(scratch, "*?[")) {
        glob_t g;
        memset(&g, 0, sizeof(g));
        if (glob(scratch, 0, NULL, &g) == 0) {
            for (size_t i = 0; i < g.gl_pathc; ++i) {
                if (*out_count >= max_words) {
                    globfree(&g);
                    return -1;
                }
                char *copy = strdup(g.gl_pathv[i]);
                if (!copy) {
                    globfree(&g);
                    return -1;
                }
                out_words[(*out_count)++] = copy;
            }
            globfree(&g);
            *n = 0;
            *has_quoted = 0;
            return 0;
        }
        globfree(&g);
    }

    /* Backslashes here encode quote protection, not user data. */
    size_t r = 0, w = 0;
    while (r < *n) {
        if (scratch[r] == '\\' && r + 1 < *n) ++r;
        scratch[w++] = scratch[r++];
    }
    *n = w;
    scratch[w] = '\0';

    char *copy = malloc(*n + 1);
    if (!copy)
        return -1;
    memcpy(copy, scratch, *n + 1);
    out_words[(*out_count)++] = copy;
    *n = 0;
    *has_quoted = 0;
    return 0;
}

/* ---- brace expansion ---- */

static int brace_add(char **out, int *count, int max, const char *s)
{
    if (*count >= max)
        return -1;
    char *copy = strdup(s);
    if (!copy)
        return -1;
    out[(*count)++] = copy;
    return 0;
}

static int brace_expand(const char *w, char **out, int *count, int max, int depth)
{
    if (depth > 8 || !w || !*w)
        return brace_add(out, count, max, w ? w : "");

    const char *open = NULL;
    char quote = 0;
    for (const char *q = w; *q; ++q) {
        if (*q == '\\' && quote != '\'' && q[1]) { ++q; continue; }
        if (*q == '\'' || *q == '"') {
            if (!quote) quote = *q;
            else if (quote == *q) quote = 0;
            continue;
        }
        if (*q == '$' && q[1] == '(' && quote != '\'') {
            const char *end = q + 1;
            if (scan_cmd_subst(&end) == 0) { q = end - 1; continue; }
        }
        if (*q == '$' && q[1] == '{' && quote != '\'') {
            int level = 1;
            q += 2;
            while (*q && level) { if (*q == '{') ++level; else if (*q == '}') --level; if (level) ++q; }
            if (!*q) break;
            continue;
        }
        if (!quote && *q == '{') {
            open = q;
            break;
        }
    }
    if (!open)
        return brace_add(out, count, max, w);

    int depth_b = 0;
    const char *close = NULL;
    for (const char *q = open; *q; ++q) {
        if (*q == '{') ++depth_b;
        else if (*q == '}') {
            --depth_b;
            if (depth_b == 0) { close = q; break; }
        }
    }
    if (!close)
        return brace_add(out, count, max, w);

    size_t prefix_len = (size_t)(open - w);
    size_t inside_len = (size_t)(close - open - 1);
    const char *suffix = close + 1;

    char *inside = malloc(inside_len + 1);
    if (!inside)
        return -1;
    memcpy(inside, open + 1, inside_len);
    inside[inside_len] = '\0';

    long long lo = 0, hi = 0, step = 1;
    int is_range = 0;
    int char_range = 0;
    char *dots = strstr(inside, "..");
    if (dots) {
        char *end1 = NULL;
        lo = strtoll(inside, &end1, 10);
        if (end1 == dots) {
            hi = strtoll(dots + 2, &end1, 10);
            char *dot2 = strstr(dots + 2, "..");
            if (dot2) {
                step = strtoll(dot2 + 2, &end1, 10);
                if (step == 0) step = 1;
                if (step == LLONG_MIN) { free(inside); return -1; }
                if (step < 0) step = -step;
                is_range = 1;
            } else if (*end1 == '\0') {
                is_range = 1;
            }
        }
        if (!is_range && inside_len == 4 && inside[1] == '.' && inside[2] == '.')
            char_range = 1;
    }

    if (char_range) {
        char from = inside[0], to = inside[3];
        if (from <= to) {
            for (char ch = from; ch <= to; ++ch) {
                char alt[2] = {ch, '\0'};
                size_t tl = prefix_len + 1 + strlen(suffix) + 1;
                char *tmp = malloc(tl);
                if (!tmp) { free(inside); return -1; }
                snprintf(tmp, tl, "%.*s%s%s", (int)prefix_len, w, alt, suffix);
                int rc = brace_expand(tmp, out, count, max, depth + 1);
                free(tmp);
                if (rc == -1) { free(inside); return -1; }
            }
        } else {
            for (char ch = from; ch >= to; --ch) {
                char alt[2] = {ch, '\0'};
                size_t tl = prefix_len + 1 + strlen(suffix) + 1;
                char *tmp = malloc(tl);
                if (!tmp) { free(inside); return -1; }
                snprintf(tmp, tl, "%.*s%s%s", (int)prefix_len, w, alt, suffix);
                int rc = brace_expand(tmp, out, count, max, depth + 1);
                free(tmp);
                if (rc == -1) { free(inside); return -1; }
            }
        }
        free(inside);
        return 0;
    }

    if (is_range) {
        if (hi < lo)
            step = -step;
        for (long long v = lo; (step > 0) ? (v <= hi) : (v >= hi); ) {
            char alt[32];
            snprintf(alt, sizeof(alt), "%lld", v);
            size_t tl = prefix_len + strlen(alt) + strlen(suffix) + 1;
            char *tmp = malloc(tl);
            if (!tmp) { free(inside); return -1; }
            snprintf(tmp, tl, "%.*s%s%s", (int)prefix_len, w, alt, suffix);
            int rc = brace_expand(tmp, out, count, max, depth + 1);
            free(tmp);
            if (rc == -1) { free(inside); return -1; }
            if (step > 0 ? (unsigned long long)hi - (unsigned long long)v < (unsigned long long)step :
                           (unsigned long long)v - (unsigned long long)hi < (unsigned long long)(-step)) break;
            v += step;
        }
        free(inside);
        return 0;
    }

    /* {a,b,c} */
    int has_comma = 0;
    for (const char *q = inside; *q; ++q) {
        if (*q == ',') { has_comma = 1; break; }
    }
    if (!has_comma) {
        free(inside);
        return brace_add(out, count, max, w);
    }

    char *parts[64];
    int pc = 0;
    int nested = 0;
    quote = 0;
    char *start = inside;
    for (char *q = inside; ; ++q) {
        if (*q == '\\' && quote != '\'' && q[1]) { ++q; continue; }
        if (*q == '\'' || *q == '"') {
            if (!quote) quote = *q;
            else if (quote == *q) quote = 0;
        }
        if (!quote && *q == '{') ++nested;
        if (!quote && *q == '}') --nested;
        if ((!quote && !nested && *q == ',') || *q == '\0') {
            char endc = *q;
            *q = '\0';
            if (pc >= 64) { free(inside); return -1; }
            parts[pc++] = start;
            if (endc == '\0')
                break;
            start = q + 1;
        }
    }
    for (int i = 0; i < pc; ++i) {
        size_t tl = prefix_len + strlen(parts[i]) + strlen(suffix) + 1;
        char *tmp = malloc(tl);
        if (!tmp) { free(inside); return -1; }
        snprintf(tmp, tl, "%.*s%s%s", (int)prefix_len, w, parts[i], suffix);
        int rc = brace_expand(tmp, out, count, max, depth + 1);
        free(tmp);
        if (rc == -1) { free(inside); return -1; }
    }
    free(inside);
    return 0;
}

int expand_word_list(const char *raw, char **out_words, int *out_count,
                     int max_words, int nosplit)
{
    *out_count = 0;
    if (!raw)
        return 0;

    if (!strcmp(raw, "\"$@\"") || !strcmp(raw, "$@")) {
        for (int i = 1; i < voish_script_argc && *out_count < max_words; ++i) {
            char *copy = strdup(voish_script_argv[i] ? voish_script_argv[i] : "");
            if (!copy)
                return -1;
            out_words[(*out_count)++] = copy;
        }
        return 0;
    }
    if (!strcmp(raw, "\"$*\"")) {
        size_t len = 0;
        for (int i = 1; i < voish_script_argc; ++i)
            len += strlen(voish_script_argv[i] ? voish_script_argv[i] : "") + 1;
        char *joined = malloc(len + 1);
        if (!joined)
            return -1;
        joined[0] = '\0';
        const char *ifs = getenv("IFS");
        char separator[2] = {ifs ? *ifs : ' ', '\0'};
        for (int i = 1; i < voish_script_argc; ++i) {
            if (i > 1)
                strcat(joined, separator);
            strcat(joined, voish_script_argv[i] ? voish_script_argv[i] : "");
        }
        if (*out_count >= max_words) {
            free(joined);
            return -1;
        }
        out_words[(*out_count)++] = joined;
        return 0;
    }

    if (nosplit)
        return expand_raw_word(raw, out_words, out_count, max_words, nosplit);

    char *cands[128];
    int cc = 0;
    if (brace_expand(raw, cands, &cc, 128, 0) == -1)
        return -1;

    for (int i = 0; i < cc; ++i) {
        int wc = 0;
        if (expand_raw_word(cands[i], out_words + *out_count, &wc,
                            max_words - *out_count, nosplit) == -1) {
            for (int j = i; j < cc; ++j)
                free(cands[j]);
            return -1;
        }
        *out_count += wc;
        free(cands[i]);
    }
    return 0;
}

static int hd_append(char **buf, size_t *len, size_t *cap,
                     const char *s, size_t n)
{
    if (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap : 256;
        while (nc < *len + n + 1)
            nc *= 2;
        char *p = realloc(*buf, nc);
        if (!p)
            return -1;
        *buf = p;
        *cap = nc;
    }
    memcpy(*buf + *len, s, n);
    *len += n;
    (*buf)[*len] = '\0';
    return 0;
}

char *expand_heredoc_text(const char *body)
{
    if (!body)
        return strdup("");
    char *out = NULL;
    size_t len = 0, cap = 0;
    const char *p = body;
    char var_buf[VOISH_MAX_INPUT];

    while (*p) {
        if (*p == '\\' && p[1]) {
            char nxt = p[1];
            if (nxt == '$' || nxt == '`' || nxt == '\\') {
                if (hd_append(&out, &len, &cap, &nxt, 1) == -1)
                    goto fail;
                p += 2;
                continue;
            }
            if (nxt == '\n') {
                p += 2;
                continue;
            }
            if (hd_append(&out, &len, &cap, p, 1) == -1)
                goto fail;
            ++p;
            continue;
        }
        if (*p == '$') {
            ++p;
            const char *val = NULL;
            if (resolve_var_value(&p, var_buf, sizeof(var_buf), &val) == -1)
                goto fail;
            if (val && hd_append(&out, &len, &cap, val, strlen(val)) == -1)
                goto fail;
            continue;
        }
        if (*p == '`') {
            const char *bt_start = p + 1;
            ++p;
            if (scan_backtick(&p) == -1)
                goto fail;
            size_t inner_len = (size_t)((p - 1) - bt_start);
            char *inner = malloc(inner_len + 1);
            if (!inner)
                goto fail;
            size_t j = 0;
            for (size_t i = 0; i < inner_len; ++i) {
                if (bt_start[i] == '\\' && i + 1 < inner_len &&
                    (bt_start[i + 1] == '`' || bt_start[i + 1] == '\\' ||
                     bt_start[i + 1] == '$'))
                    inner[j++] = bt_start[++i];
                else
                    inner[j++] = bt_start[i];
            }
            inner[j] = '\0';
            int rc = eval_command_subst(inner, var_buf, VOISH_MAX_INPUT);
            free(inner);
            if (rc == -1)
                goto fail;
            if (hd_append(&out, &len, &cap, var_buf, strlen(var_buf)) == -1)
                goto fail;
            continue;
        }
        if (hd_append(&out, &len, &cap, p, 1) == -1)
            goto fail;
        ++p;
    }
    if (!out)
        return strdup("");
    return out;
fail:
    free(out);
    return NULL;
}

static int is_raw_assignment(const char *raw)
{
    if (!raw || (!isalpha((unsigned char)raw[0]) && raw[0] != '_'))
        return 0;
    const char *p = raw + 1;
    while (*p && *p != '=') {
        if (!isalnum((unsigned char)*p) && *p != '_')
            return 0;
        ++p;
    }
    return *p == '=';
}

static int push_protected(char *scratch, size_t *n, char c)
{
    if (strchr("*?[\\", c) && push_char(scratch, n, '\\') == -1) return -1;
    return push_char(scratch, n, c);
}

static int append_ifs_split(char *scratch, size_t *n, int *has_quoted,
                            const char *val, const char *ifs, int nosplit,
                            char **out_words, int *out_count, int max_words)
{
    if (!val)
        return 0;
    if (nosplit) {
        for (; *val; ++val)
            if (push_protected(scratch, n, *val) != 0) return -1;
        return 0;
    }
    if (*ifs == '\0') return push_str(scratch, n, val);

    const char *vp = val;
    while (*vp) {
        if (is_ifs_whitespace(*vp, ifs)) {
            while (*vp && is_ifs_whitespace(*vp, ifs))
                ++vp;
            if (*n > 0 || *has_quoted) {
                if (emit_word(scratch, n, has_quoted,
                              out_words, out_count, max_words) == -1)
                    return -1;
            }
        } else if (is_ifs_char(*vp, ifs)) {
            ++vp;
            *has_quoted = 1;
            if (emit_word(scratch, n, has_quoted,
                          out_words, out_count, max_words) == -1)
                return -1;
            while (*vp && is_ifs_whitespace(*vp, ifs))
                ++vp;
        } else {
            if (push_char(scratch, n, *vp++) == -1)
                return -1;
        }
    }
    return 0;
}

static int expand_raw_impl(const char *raw, char **out_words, int *out_count,
                           int max_words, int nosplit);

static int expand_raw_word(const char *raw, char **out_words, int *out_count,
                           int max_words, int nosplit)
{
    static int depth;
    if (depth >= VOISH_MAX_EXPANSION_DEPTH) {
        fprintf(stderr, "voish: expansion nesting limit exceeded\n");
        return -1;
    }
    ++depth;
    int rc = expand_raw_impl(raw, out_words, out_count, max_words, nosplit);
    --depth;
    return rc;
}

static int expand_raw_impl(const char *raw, char **out_words, int *out_count,
                           int max_words, int nosplit)
{
    char scratch[VOISH_MAX_INPUT];
    char *var_buf = malloc(VOISH_MAX_INPUT);
    if (!var_buf)
        return -1;

    size_t n = 0;
    int has_quoted = 0;
    char quote = 0;
    const char *p = raw;

    const char *ifs = getenv("IFS");
    if (!ifs)
        ifs = " \t\n";

    *out_count = 0;

    if (*p == '~') {
        if (expand_tilde_prefix(scratch, &n, &p) == -1) {
            free(var_buf);
            return -1;
        }
    }

    while (*p) {
        char c = *p++;

        if (c == '\\' && quote != '\'') {
            if (!*p) {
                free(var_buf);
                return -1;
            }
            if (*p == '\n') {
                ++p;
                continue;
            }
            if (quote == '"') {
                char next = *p;
                if (next == '"' || next == '\\' || next == '$' || next == '`') {
                    ++p;
                    if (push_protected(scratch, &n, next) == -1) {
                        free(var_buf);
                        return -1;
                    }
                } else {
                    if (push_protected(scratch, &n, '\\') == -1) {
                        free(var_buf);
                        return -1;
                    }
                }
            } else {
                if (push_protected(scratch, &n, *p++) == -1) {
                    free(var_buf);
                    return -1;
                }
            }
        } else if (c == '\'' || c == '"') {
            if (!quote) {
                quote = c;
                has_quoted = 1;
            } else if (quote == c) {
                quote = 0;
            } else {
                if (push_char(scratch, &n, c) == -1) {
                    free(var_buf);
                    return -1;
                }
            }
        } else if (c == '`' && quote != '\'') {
            const char *bt_start = p;
            --p;
            if (scan_backtick(&p) == -1) {
                free(var_buf);
                return -1;
            }
            size_t bt_len = (size_t)((p - 1) - bt_start);
            char *inner = malloc(bt_len + 1);
            if (!inner) {
                free(var_buf);
                return -1;
            }
            size_t j = 0;
            for (size_t i = 0; i < bt_len; ++i) {
                if (bt_start[i] == '\\' && i + 1 < bt_len &&
                    (bt_start[i + 1] == '`' || bt_start[i + 1] == '\\' ||
                     bt_start[i + 1] == '$')) {
                    inner[j++] = bt_start[++i];
                } else {
                    inner[j++] = bt_start[i];
                }
            }
            inner[j] = '\0';
            int rc = eval_command_subst(inner, var_buf, VOISH_MAX_INPUT);
            free(inner);
            if (rc == -1 ||
                append_ifs_split(scratch, &n, &has_quoted, var_buf, ifs,
                                 nosplit || quote == '"',
                                 out_words, out_count, max_words) == -1) {
                free(var_buf);
                return -1;
            }
        } else if (c == '$' && *p == '\'' && !quote) {
            ++p; /* skip opening quote */
            has_quoted = 1;
            while (*p && *p != '\'') {
                char qc = *p++;
                if (qc == '\\' && *p) {
                    char e = *p++;
                    switch (e) {
                    case 'n': qc = '\n'; break;
                    case 't': qc = '\t'; break;
                    case 'r': qc = '\r'; break;
                    case 'a': qc = '\a'; break;
                    case 'b': qc = '\b'; break;
                    case 'f': qc = '\f'; break;
                    case 'v': qc = '\v'; break;
                    case 'e': qc = 27; break;
                    case '\\': qc = '\\'; break;
                    case '\'': qc = '\''; break;
                    case '"': qc = '"'; break;
                    case 'x': {
                        int val = 0, digits = 0;
                        while (digits < 2 && isxdigit((unsigned char)*p)) {
                            int d = *p <= '9' ? *p - '0' :
                                    (*p | 32) - 'a' + 10;
                            val = val * 16 + d;
                            ++p;
                            ++digits;
                        }
                        qc = digits ? (char)val : 'x';
                        break;
                    }
                    default:
                        if (e >= '0' && e <= '7') {
                            int val = e - '0';
                            for (int d = 1; d < 3 && *p >= '0' && *p <= '7'; ++d)
                                val = val * 8 + (*p++ - '0');
                            qc = (char)val;
                        } else {
                            qc = e;
                        }
                    }
                }
                if (push_protected(scratch, &n, qc) == -1) {
                    free(var_buf);
                    return -1;
                }
            }
            if (*p == '\'')
                ++p;
        } else if (c == '$' && *p == '"' && !quote) {
            ++p;
            quote = '"';
            has_quoted = 1;
        } else if (c == '~' && !quote && is_raw_assignment(raw) && p > raw + 1 &&
                   (p[-2] == '=' || p[-2] == ':')) {
            --p;
            if (expand_tilde_prefix(scratch, &n, &p) != 0) { free(var_buf); return -1; }
        } else if (c == '$' && *p == '@' && quote == '"' && !nosplit) {
            ++p;
            for (int i = 1; i < voish_script_argc; ++i) {
                if (i > 1 && emit_word(scratch, &n, &has_quoted, out_words, out_count, max_words) != 0) {
                    free(var_buf); return -1;
                }
                has_quoted = 1;
                if (append_ifs_split(scratch, &n, &has_quoted, voish_script_argv[i], ifs, 1,
                                     out_words, out_count, max_words) != 0) { free(var_buf); return -1; }
            }
        } else if (c == '$' && quote != '\'') {
            const char *val = NULL;
            if (resolve_var_value(&p, var_buf, VOISH_MAX_INPUT, &val) == -1) {
                free(var_buf);
                return -1;
            }
            if (append_ifs_split(scratch, &n, &has_quoted, val, ifs,
                                 nosplit || quote == '"',
                                 out_words, out_count, max_words) == -1) {
                free(var_buf);
                return -1;
            }
        } else {
            if ((quote || nosplit ? push_protected(scratch, &n, c) :
                 (c == '\\' ? push_protected(scratch, &n, c) : push_char(scratch, &n, c))) == -1) {
                free(var_buf);
                return -1;
            }
        }
    }

    free(var_buf);

    if (nosplit)
        has_quoted = 1;

    if (emit_word(scratch, &n, &has_quoted, out_words, out_count, max_words) == -1)
        return -1;

    return 0;
}

int is_redir_token(TokenType t)
{
    return t == TOK_IN || t == TOK_OUT || t == TOK_APPEND ||
           t == TOK_ERR_OUT || t == TOK_ERR_APPEND ||
           t == TOK_ERR_TO_OUT || t == TOK_OUT_TO_ERR ||
           t == TOK_BOTH_OUT || t == TOK_BOTH_APPEND ||
           t == TOK_HERESTRING || t == TOK_HEREDOC || t == TOK_HEREDOC_LITERAL;
}

static int command_add_redir(Command *c, TokenType type, char *target)
{
    if (c->redir_count >= VOISH_MAX_REDIRS) {
        free(target);
        return -1;
    }
    c->redirs[c->redir_count].type = type;
    c->redirs[c->redir_count].target = target;
    c->redir_count++;
    return 0;
}

static int expand_assignments(Command *cmd)
{
    char *saved[VOISH_MAX_ARGS] = {0};
    int exported[VOISH_MAX_ARGS] = {0};
    int applied = 0, result = 0;
    for (int i = 0; i < cmd->envc; ++i) {
        char *raw = cmd->env[i];
        char *eq = strchr(raw, '=');
        *eq = '\0';
        const char *old = getenv(raw);
        saved[i] = old ? strdup(old) : NULL;
        exported[i] = voish_var_exported(raw);
        if (old && !saved[i]) { *eq = '='; result = -1; break; }
        *eq = '=';
        char *words[2]; int wc = 0;
        if (expand_raw_word(raw, words, &wc, 2, 1) != 0 || wc != 1) {
            for (int k = 0; k < wc; ++k) free(words[k]);
            free(saved[i]); saved[i] = NULL; result = -1; break;
        }
        cmd->env[i] = words[0];
        free(raw);
        eq = strchr(words[0], '=');
        *eq = '\0';
        int rc = setenv(words[0], eq + 1, 1);
        *eq = '=';
        ++applied;
        if (rc != 0) { result = -1; break; }
    }
    for (int i = applied - 1; i >= 0; --i) {
        char *eq = strchr(cmd->env[i], '=');
        *eq = '\0';
        if (saved[i]) setenv(cmd->env[i], saved[i], 1);
        else unsetenv(cmd->env[i]);
        voish_export_var(cmd->env[i], exported[i]);
        *eq = '=';
        free(saved[i]);
    }
    return result;
}

int parse_redirections(Token *tokens, int count, int *pos, Command *cmd)
{
    while (*pos < count && is_redir_token(tokens[*pos].type)) {
        TokenType op = tokens[*pos].type;
        ++*pos;
        if (op == TOK_ERR_TO_OUT || op == TOK_OUT_TO_ERR) {
            if (command_add_redir(cmd, op, NULL) == -1)
                return -1;
            continue;
        }
        if (*pos >= count || tokens[*pos].type != TOK_WORD)
            return -1;
        char *expanded[VOISH_MAX_ARGS];
        int exp_count = 0;
        if (op == TOK_HEREDOC || op == TOK_HEREDOC_LITERAL) {
            expanded[0] = op == TOK_HEREDOC ? expand_heredoc_text(tokens[*pos].value) :
                                            strdup(tokens[*pos].value ? tokens[*pos].value : "");
            if (!expanded[0]) return -1;
            exp_count = 1;
        } else if (expand_raw_word(tokens[*pos].value, expanded, &exp_count,
                            VOISH_MAX_ARGS, 1) == -1 || exp_count != 1) {
            for (int k = 0; k < exp_count; ++k)
                free(expanded[k]);
            return -1;
        }
        if (command_add_redir(cmd, op, expanded[0]) == -1)
            return -1;
        ++*pos;
    }
    return 0;
}

void free_pipeline(Pipeline *pl)
{
    if (!pl)
        return;
    for (int i = 0; i < pl->count; ++i) {
        Command *c = &pl->commands[i];
        for (int j = 0; j < c->argc; ++j) {
            free(c->argv[j]);
            c->argv[j] = NULL;
        }
        c->argc = 0;
        for (int j = 0; j < c->envc; ++j) {
            free(c->env[j]);
            c->env[j] = NULL;
        }
        c->envc = 0;
        for (int j = 0; j < c->redir_count; ++j) {
            free(c->redirs[j].target);
            c->redirs[j].target = NULL;
        }
        c->redir_count = 0;
    }
    pl->count = 0;
}

int parse_pipeline(Token *tokens, int count, int *pos, Pipeline *pl)
{
    pl->count = 1;
    pl->background = 0;
    Command *cmd = &pl->commands[0];
    memset(cmd, 0, sizeof(*cmd));
    int saw_any = 0;

    while (*pos < count) {
        Token *t = &tokens[*pos];

        if (t->type == TOK_PIPE) {
            if (!saw_any || pl->count >= VOISH_MAX_COMMANDS) {
                free_pipeline(pl);
                return -1;
            }
            cmd->argv[cmd->argc] = NULL;
            cmd->env[cmd->envc] = NULL;
            cmd = &pl->commands[pl->count++];
            memset(cmd, 0, sizeof(*cmd));
            saw_any = 0;
            ++*pos;
            while (*pos < count && tokens[*pos].type == TOK_NEWLINE)
                ++*pos;
            continue;
        }

        if (t->type != TOK_WORD && !is_redir_token(t->type))
            break;

        saw_any = 1;

        if (t->type == TOK_WORD) {
            if (cmd->argc == 0 && is_raw_assignment(t->value)) {
                char *copy = strdup(t->value);
                if (!copy || cmd->envc >= VOISH_MAX_ARGS - 1) {
                    free(copy);
                    free_pipeline(pl);
                    return -1;
                }
                cmd->env[cmd->envc++] = copy;
                ++*pos;
                continue;
            }

            char *expanded[VOISH_MAX_ARGS];
            int exp_count = 0;
            if (expand_word_list(t->value, expanded, &exp_count,
                                 VOISH_MAX_ARGS - 1 - cmd->argc, 0) == -1) {
                for (int k = 0; k < exp_count; ++k)
                    free(expanded[k]);
                free_pipeline(pl);
                return -1;
            }
            for (int k = 0; k < exp_count; ++k) {
                cmd->argv[cmd->argc++] = expanded[k];
            }
            ++*pos;
        } else if (parse_redirections(tokens, count, pos, cmd) == -1) {
            free_pipeline(pl);
            return -1;
        }
    }

    if (!saw_any) {
        free_pipeline(pl);
        return -1;
    }

    for (int i = 0; i < pl->count; ++i) {
        if (expand_assignments(&pl->commands[i]) != 0) { free_pipeline(pl); return -1; }
        pl->commands[i].argv[pl->commands[i].argc] = NULL;
        pl->commands[i].env[pl->commands[i].envc] = NULL;
    }
    return 0;
}

/* Completeness uses the lexer; grammar validation remains in shell.c. */
int parser_input_complete(const char *input)
{
    if (!input || !*input)
        return 1;
    size_t end = strlen(input);
    if (end && input[end - 1] == '\n') {
        size_t slash = end - 1;
        while (slash && input[slash - 1] == '\\') --slash;
        if ((end - 1 - slash) & 1) return 0;
    }
    TokenList list;
    if (tokenize_input(input, &list, 0) < 0) return 0;
    int paren_depth = 0;
    int brace_depth = 0;
    int if_depth = 0;
    int loop_depth = 0;
    int loop_pending = 0;
    int case_depth = 0;
    int at_cmd_pos = 1;
    int after_rparen = 0;
    int trailing_cont = 0;

    for (int i = 0; i < list.count; ++i) {
        Token *token = &list.items[i];
        if (token->type == TOK_AND || token->type == TOK_OR || token->type == TOK_PIPE) {
            trailing_cont = 1;
            at_cmd_pos = 1;
            continue;
        }
        if (token->type == TOK_SEMI || token->type == TOK_NEWLINE || token->type == TOK_BACKGROUND ||
            token->type == TOK_DSEMI || token->type == TOK_SEMI_AMP || token->type == TOK_DSEMI_AMP) {
            at_cmd_pos = 1;
            continue;
        }
        trailing_cont = 0;
        if (token->type == TOK_LPAREN) {
            ++paren_depth;
            at_cmd_pos = 1;
            continue;
        }
        if (token->type == TOK_RPAREN) {
            if (paren_depth > 0)
                --paren_depth;
            at_cmd_pos = case_depth > 0;
            after_rparen = 1;
            continue;
        }
        if (is_redir_token(token->type)) {
            if (token->type != TOK_ERR_TO_OUT && token->type != TOK_OUT_TO_ERR) ++i;
            continue;
        }
        const char *wstart = token->value ? token->value : "";
        size_t wlen = strlen(wstart);
        int brace_pos = at_cmd_pos || (after_rparen && wlen == 1 && *wstart == '{');
        after_rparen = 0;
        if (brace_pos && !token->quoted) {
            if (wlen == 2 && !strncmp(wstart, "if", 2)) {
                ++if_depth;
            } else if (wlen == 2 && !strncmp(wstart, "fi", 2)) {
                if (if_depth > 0)
                    --if_depth;
            } else if (wlen == 1 && *wstart == '{') {
                ++brace_depth;
            } else if (wlen == 1 && *wstart == '}') {
                if (brace_depth > 0)
                    --brace_depth;
            } else if ((wlen == 4 && !strncmp(wstart, "then", 4)) ||
                       (wlen == 4 && !strncmp(wstart, "else", 4)) ||
                       (wlen == 4 && !strncmp(wstart, "elif", 4))) {
                at_cmd_pos = 1;
                continue;
            } else if (case_depth == 0 &&
                       ((wlen == 3 && !strncmp(wstart, "for", 3)) ||
                        (wlen == 5 && !strncmp(wstart, "while", 5)) ||
                        (wlen == 5 && !strncmp(wstart, "until", 5)))) {
                ++loop_pending;
            } else if (case_depth == 0 && wlen == 2 &&
                       !strncmp(wstart, "do", 2)) {
                loop_pending = 0;
                ++loop_depth;
            } else if (case_depth == 0 && wlen == 4 &&
                       !strncmp(wstart, "done", 4)) {
                if (loop_depth > 0)
                    --loop_depth;
            } else if (wlen == 4 && !strncmp(wstart, "case", 4)) {
                ++case_depth;
            } else if (wlen == 4 && !strncmp(wstart, "esac", 4)) {
                if (case_depth > 0)
                    --case_depth;
            }
        }
        at_cmd_pos = 0;
    }

    free_token_list(&list);
    return !trailing_cont && paren_depth == 0 &&
           brace_depth == 0 && if_depth == 0 && loop_depth == 0 &&
           loop_pending == 0 && case_depth == 0;
}
