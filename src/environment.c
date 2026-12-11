#define VOISH_ENV_IMPLEMENTATION
#include "voish.h"
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* Inherited exported values stay in environ. Allocate only for changed names. */
typedef struct ShellVar {
    char *name;
    char *value;
    int exported;
    struct ShellVar *next;
} ShellVar;

static ShellVar *variables;

static ShellVar *find_var(const char *name)
{
    for (ShellVar *v = variables; v; v = v->next)
        if (!strcmp(v->name, name))
            return v;
    return NULL;
}

static ShellVar *make_var(const char *name)
{
    if (!name || (!isalpha((unsigned char)*name) && *name != '_')) {
        errno = EINVAL;
        return NULL;
    }
    for (const char *p = name + 1; *p; ++p)
        if (!isalnum((unsigned char)*p) && *p != '_') {
            errno = EINVAL;
            return NULL;
        }
    ShellVar *v = find_var(name);
    if (v)
        return v;
    v = calloc(1, sizeof(*v));
    if (!v)
        return NULL;
    v->name = strdup(name);
    const char *old = getenv(name);
    v->value = old ? strdup(old) : NULL;
    v->exported = old != NULL;
    if (!v->name || (old && !v->value)) {
        free(v->name);
        free(v->value);
        free(v);
        return NULL;
    }
    v->next = variables;
    variables = v;
    return v;
}

char *voish_getvar(const char *name)
{
    ShellVar *v = find_var(name);
    return v ? v->value : getenv(name);
}

int voish_var_exported(const char *name)
{
    ShellVar *v = find_var(name);
    return v ? v->exported : getenv(name) != NULL;
}

int voish_setvar(const char *name, const char *value, int overwrite)
{
    ShellVar *v = make_var(name);
    if (!v)
        return -1;
    if (!overwrite && v->value)
        return 0;
    char *copy = strdup(value);
    if (!copy)
        return -1;
    if (v->exported && setenv(name, value, 1) == -1) {
        free(copy);
        return -1;
    }
    free(v->value);
    v->value = copy;
    return 0;
}

int voish_unsetvar(const char *name)
{
    ShellVar *v = find_var(name);
    if (unsetenv(name) == -1)
        return -1;
    if (v) {
        free(v->value);
        v->value = NULL;
        v->exported = 0;
    }
    return 0;
}

int voish_export_var(const char *name, int exported)
{
    ShellVar *v = make_var(name);
    if (!v)
        return -1;
    if (exported && v->value) {
        if (setenv(name, v->value, 1) == -1)
            return -1;
    } else if (unsetenv(name) == -1) {
        return -1;
    }
    v->exported = exported;
    return 0;
}

void voish_vars_destroy(void)
{
    while (variables) {
        ShellVar *v = variables;
        variables = v->next;
        free(v->name);
        free(v->value);
        free(v);
    }
}
