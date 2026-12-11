#define _POSIX_C_SOURCE 200809L
#include "voish.h"

#include <stdio.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static size_t disk_line_count = 0;

static FILE *history_open(const char *path, int flags, const char *mode)
{
    int fd = open(path, flags | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid()) {
        close(fd);
        return NULL;
    }
    if (flags & (O_WRONLY | O_RDWR)) (void)fchmod(fd, 0600);
    FILE *f = fdopen(fd, mode);
    if (!f) close(fd);
    return f;
}

static int reserve(VoishHistory *h)
{
    if (h->count < h->capacity)
        return 0;
    size_t cap = h->capacity ? h->capacity * 2 : 32;
    char **p = realloc(h->items, cap * sizeof(*p));
    if (!p)
        return -1;
    h->items = p;
    h->capacity = cap;
    return 0;
}

static int store(VoishHistory *h, const char *line)
{
    if (!line || !*line)
        return 0;
    if (h->max_entries == 0)
        h->max_entries = VOISH_MAX_HISTORY;
    if (h->count && !strcmp(h->items[h->count - 1], line))
        return 0;

    char *copy = strdup(line);
    if (!copy)
        return -1;

    if (h->count >= h->max_entries) {
        free(h->items[0]);
        memmove(h->items, h->items + 1,
                (h->count - 1) * sizeof(*h->items));
        h->items[h->count - 1] = copy;
        return 0;
    }

    if (reserve(h) == -1) {
        free(copy);
        return -1;
    }
    h->items[h->count++] = copy;
    return 0;
}

static void history_compact(const VoishHistory *h)
{
    if (!h->path)
        return;

    char tmp_path[4096];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.XXXXXX", h->path);
    if (n <= 0 || (size_t)n >= sizeof(tmp_path))
        return;

    int fd = mkstemp(tmp_path);
    if (fd < 0) return;
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp_path); return; }

    for (size_t i = 0; i < h->count; ++i) {
        fprintf(f, "%s\n", h->items[i]);
    }
    if (fclose(f) == 0) {
        if (rename(tmp_path, h->path) == 0) {
            disk_line_count = h->count;
        } else {
            unlink(tmp_path);
        }
    } else {
        unlink(tmp_path);
    }
}

void history_set_limit(VoishHistory *h, size_t max_entries)
{
    if (!h || max_entries == 0)
        return;
    h->max_entries = max_entries;
    while (h->count > h->max_entries) {
        free(h->items[0]);
        memmove(h->items, h->items + 1,
                (h->count - 1) * sizeof(*h->items));
        h->count--;
    }
}

int history_init(VoishHistory *h)
{
    memset(h, 0, sizeof(*h));
    h->max_entries = VOISH_MAX_HISTORY;
    disk_line_count = 0;

    const char *home = getenv("HOME");
    if (!home)
        return 0;

    size_t n = strlen(home) + sizeof("/.voish_history");
    h->path = malloc(n);
    if (!h->path)
        return -1;
    snprintf(h->path, n, "%s/.voish_history", home);

    FILE *f = history_open(h->path, O_RDONLY, "r");
    if (!f)
        return 0;

    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    while ((len = getline(&line, &cap, f)) != -1) {
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (len > 0) {
            ++disk_line_count;
            (void)store(h, line);
        }
    }
    free(line);
    fclose(f);

    if (disk_line_count > h->max_entries * 2)
        history_compact(h);

    return 0;
}

int history_add(VoishHistory *h, const char *line)
{
    if (!line || !*line)
        return 0;

    size_t prev_count = h->count;
    int same_as_last = (h->count > 0 && !strcmp(h->items[h->count - 1], line));

    if (store(h, line) == -1)
        return -1;

    if (!same_as_last && h->path) {
        FILE *f = history_open(h->path, O_WRONLY | O_CREAT | O_APPEND, "a");
        if (f) {
            fprintf(f, "%s\n", line);
            fclose(f);
            ++disk_line_count;
        }
        (void)prev_count;
        if (disk_line_count > h->max_entries * 2)
            history_compact(h);
    }
    return 0;
}

void history_print(const VoishHistory *h)
{
    for (size_t i = 0; i < h->count; i++)
        printf("%5zu  %s\n", i + 1, h->items[i]);
}

void history_clear(VoishHistory *h)
{
    if (!h)
        return;
    for (size_t i = 0; i < h->count; i++)
        free(h->items[i]);
    h->count = 0;
    disk_line_count = 0;
    if (h->path) {
        FILE *f = history_open(h->path, O_WRONLY | O_CREAT, "w");
        if (f) {
            (void)ftruncate(fileno(f), 0);
            fclose(f);
        }
    }
}

void history_destroy(VoishHistory *h)
{
    for (size_t i = 0; i < h->count; i++)
        free(h->items[i]);
    free(h->items);
    free(h->path);
    memset(h, 0, sizeof(*h));
}
