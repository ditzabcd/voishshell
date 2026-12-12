#define _POSIX_C_SOURCE 200809L
#include "voish.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_MATCHES 256

typedef struct {
    char *items[MAX_MATCHES];
    int is_dir[MAX_MATCHES];
    int count;
} MatchList;

static void matches_add(MatchList *ml, const char *name, int dir_flag)
{
    if (ml->count >= MAX_MATCHES)
        return;
    for (int i = 0; i < ml->count; ++i) {
        if (!strcmp(ml->items[i], name))
            return;
    }
    char *copy = strdup(name);
    if (!copy)
        return;
    ml->items[ml->count] = copy;
    ml->is_dir[ml->count] = dir_flag;
    ++ml->count;
}

static void matches_free(MatchList *ml)
{
    for (int i = 0; i < ml->count; ++i)
        free(ml->items[i]);
    ml->count = 0;
}

static void matches_sort(MatchList *ml)
{
    for (int i = 1; i < ml->count; ++i) {
        int j = i;
        while (j > 0 && strcmp(ml->items[j - 1], ml->items[j]) > 0) {
            char *name = ml->items[j];
            ml->items[j] = ml->items[j - 1];
            ml->items[j - 1] = name;
            int dir = ml->is_dir[j];
            ml->is_dir[j] = ml->is_dir[j - 1];
            ml->is_dir[j - 1] = dir;
            --j;
        }
    }
}

static void collect_dir_matches(MatchList *ml, const char *dir_path,
                                const char *prefix, size_t plen,
                                int exec_only)
{
    DIR *d = opendir(dir_path);
    if (!d)
        return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.' && prefix[0] != '.')
            continue;
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, ".."))
            continue;
        if (strncmp(ent->d_name, prefix, plen) != 0)
            continue;

        char full[4096];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full))
            continue;

        struct stat st;
        int is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        if (exec_only) {
            if (is_dir || access(full, X_OK) != 0)
                continue;
        }
        matches_add(ml, ent->d_name, is_dir);
    }
    closedir(d);
}

static void collect_command_matches(MatchList *ml, const char *prefix, size_t plen)
{
    static const char *const cmds[] = {
        "alias", "bg", "cd", "clear", "command", "echo", "exec",
        "exit", "export", "false", "fg", "history", "jobs", "printf",
        "pwd", "source", "true", "type", "unalias", "unset", NULL
    };

    for (int i = 0; cmds[i]; ++i) {
        if (strncmp(cmds[i], prefix, plen) == 0)
            matches_add(ml, cmds[i], 0);
    }

    const char *path_env = getenv("PATH");
    if (!path_env)
        path_env = "/usr/bin:/bin";

    const char *p = path_env;
    while (ml->count < MAX_MATCHES) {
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

        if (dir[0] != '\0')
            collect_dir_matches(ml, dir, prefix, plen, 1);

        if (!colon)
            break;
        p = colon + 1;
    }
}

static size_t common_prefix_len(const MatchList *ml)
{
    if (ml->count == 0)
        return 0;
    size_t len = strlen(ml->items[0]);
    for (int i = 1; i < ml->count; ++i) {
        size_t j = 0;
        while (j < len && ml->items[0][j] == ml->items[i][j])
            ++j;
        len = j;
    }
    return len;
}

int completion_complete(char *buf, size_t *len, size_t *cur, size_t max_len)
{
    size_t word_start = *cur;
    while (word_start > 0 &&
           buf[word_start - 1] != ' ' && buf[word_start - 1] != '\t' &&
           buf[word_start - 1] != '\n' &&
           buf[word_start - 1] != ';' && buf[word_start - 1] != '|' &&
           buf[word_start - 1] != '&') {
        --word_start;
    }

    size_t check = word_start;
    while (check > 0 && (buf[check - 1] == ' ' || buf[check - 1] == '\t'))
        --check;
    int is_first_word = (check == 0 ||
                         buf[check - 1] == ';' || buf[check - 1] == '\n' ||
                         buf[check - 1] == '|' ||
                         buf[check - 1] == '&');

    size_t tok_len = *cur - word_start;
    char token[2048];
    if (tok_len >= sizeof(token))
        return 0;
    memcpy(token, buf + word_start, tok_len);
    token[tok_len] = '\0';

    MatchList ml;
    memset(&ml, 0, sizeof(ml));

    const char *slash = strrchr(token, '/');
    size_t replace_start = word_start;
    const char *prefix = token;

    if (slash) {
        char dir_part[2048];
        size_t dlen = (size_t)(slash - token + 1);
        memcpy(dir_part, token, dlen);
        dir_part[dlen] = '\0';

        char resolved_dir[4096];
        if (dir_part[0] == '~' && (dir_part[1] == '/' || dir_part[1] == '\0')) {
            const char *home = getenv("HOME");
            if (home)
                snprintf(resolved_dir, sizeof(resolved_dir), "%s%s", home, dir_part + 1);
            else
                snprintf(resolved_dir, sizeof(resolved_dir), "%s", dir_part);
        } else {
            snprintf(resolved_dir, sizeof(resolved_dir), "%s", dir_part);
        }

        replace_start = word_start + dlen;
        prefix = slash + 1;
        collect_dir_matches(&ml, resolved_dir, prefix, strlen(prefix), 0);
    } else if (is_first_word) {
        collect_command_matches(&ml, token, tok_len);
    } else {
        collect_dir_matches(&ml, ".", token, tok_len, 0);
    }

    if (ml.count == 0)
        return 0;

    if (ml.count > 1)
        matches_sort(&ml);

    size_t plen = strlen(prefix);
    size_t cplen = (ml.count == 1) ? strlen(ml.items[0]) : common_prefix_len(&ml);

    int listed = 0;
    if (cplen > plen) {
        char insertion[4096];
        size_t add = 0;
        for (size_t i = plen; i < cplen; ++i) {
            char c = ml.items[0][i];
            if (strchr(" \t\n\\'\"`$;&|<>(){}[]*?!#~", c)) insertion[add++] = '\\';
            insertion[add++] = c;
        }
        int add_suffix = (ml.count == 1);
        char suffix = ml.is_dir[0] ? '/' : ' ';
        size_t total_add = add + (add_suffix ? 1 : 0);

        if (*len + total_add < max_len) {
            memmove(buf + *cur + total_add, buf + *cur, *len - *cur + 1);
            memcpy(buf + *cur, insertion, add);
            *cur += add;
            *len += add;
            if (add_suffix) {
                buf[*cur] = suffix;
                ++*cur;
                ++*len;
            }
        }
    } else if (ml.count > 1) {
        listed = 1;
        fputc('\n', stdout);
        int limit = ml.count > 40 ? 40 : ml.count;
        for (int i = 0; i < limit; ++i) {
            printf("%-22s%s", ml.items[i], ((i + 1) % 4 == 0) ? "\n" : "");
        }
        if (limit % 4 != 0)
            fputc('\n', stdout);
        if (ml.count > limit)
            printf("... (%d more)\n", ml.count - limit);
    }

    (void)replace_start;
    matches_free(&ml);
    return listed;
}
