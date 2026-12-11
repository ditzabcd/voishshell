#include "voish.h"

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NUMBER = 256, NAME, OR, AND, EQ, NE, LE, GE, SHL, SHR, POW,
       ADDSET, SUBSET, MULSET, DIVSET, MODSET, LSET, RSET, ASET, XSET, OSET,
       INC, DEC };
typedef struct {
    const char *p;
    int token, error, depth, variable_depth;
    uint64_t number;
    char name[256];
} Arithmetic;
typedef struct { uint64_t value; char name[256]; } Value;

static void next(Arithmetic *a)
{
    while (isspace((unsigned char)*a->p)) ++a->p;
    a->token = (unsigned char)*a->p;
    if (!*a->p) return;
    if (isdigit((unsigned char)*a->p)) {
        char *end;
        a->number = strtoull(a->p, &end, 0);
        if (end == a->p) { a->error = 1; ++a->p; return; }
        a->p = end;
        a->token = NUMBER;
        return;
    }
    if (isalpha((unsigned char)*a->p) || *a->p == '_') {
        size_t n = 0;
        while (isalnum((unsigned char)*a->p) || *a->p == '_') {
            if (n + 1 < sizeof(a->name)) a->name[n++] = *a->p;
            else a->error = 1;
            ++a->p;
        }
        a->name[n] = '\0';
        a->token = NAME;
        return;
    }
    static const struct { const char *text; int token; } operators[] = {
        {"<<=", LSET}, {">>=", RSET}, {"||", OR}, {"&&", AND},
        {"==", EQ}, {"!=", NE}, {"<=", LE}, {">=", GE}, {"<<", SHL},
        {">>", SHR}, {"**", POW}, {"+=", ADDSET}, {"-=", SUBSET},
        {"*=", MULSET}, {"/=", DIVSET}, {"%=", MODSET}, {"&=", ASET},
        {"^=", XSET}, {"|=", OSET}, {"++", INC}, {"--", DEC}
    };
    for (size_t i = 0; i < sizeof(operators) / sizeof(*operators); ++i) {
        size_t n = strlen(operators[i].text);
        if (!strncmp(a->p, operators[i].text, n)) {
            a->token = operators[i].token;
            a->p += n;
            return;
        }
    }
    ++a->p;
}

static int precedence(int op)
{
    switch (op) {
    case ',': return 1;
    case '=': case ADDSET: case SUBSET: case MULSET: case DIVSET: case MODSET:
    case LSET: case RSET: case ASET: case XSET: case OSET: return 2;
    case '?': return 3;
    case OR: return 4; case AND: return 5;
    case '|': return 6; case '^': return 7; case '&': return 8;
    case EQ: case NE: return 9;
    case '<': case '>': case LE: case GE: return 10;
    case SHL: case SHR: return 11;
    case '+': case '-': return 12;
    case '*': case '/': case '%': return 13;
    case POW: return 14;
    default: return 0;
    }
}

static Value expression(Arithmetic *a, int minimum, int evaluate);

static void assign(Arithmetic *a, const char *name, uint64_t value, int evaluate)
{
    if (!*name) { a->error = 1; return; }
    if (!evaluate) return;
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", (long long)(int64_t)value);
    if (setenv(name, buf, 1) != 0) a->error = 1;
}

static uint64_t variable(Arithmetic *a, const char *name, int evaluate)
{
    if (!evaluate) return 0;
    const char *text = getenv(name);
    if (!text || !*text) return 0;
    if (a->variable_depth >= VOISH_MAX_CALL_DEPTH) { a->error = 1; return 0; }
    Arithmetic nested = {.p = text, .depth = a->depth,
                         .variable_depth = a->variable_depth + 1};
    next(&nested);
    Value v = expression(&nested, 1, 1);
    if (nested.error || nested.token) a->error = 1;
    return v.value;
}

static Value unary(Arithmetic *a, int evaluate)
{
    Value v = {0, ""};
    if (++a->depth > VOISH_MAX_CALL_DEPTH) { a->error = 1; --a->depth; return v; }
    int op = a->token;
    if (op == '+' || op == '-' || op == '!' || op == '~' || op == INC || op == DEC) {
        next(a);
        v = unary(a, evaluate);
        if (op == INC || op == DEC) {
            v.value += op == INC ? UINT64_C(1) : UINT64_MAX;
            assign(a, v.name, v.value, evaluate);
        } else if (op == '-') v.value = UINT64_C(0) - v.value;
        else if (op == '!') v.value = !v.value;
        else if (op == '~') v.value = ~v.value;
        v.name[0] = '\0';
    } else if (op == NUMBER) {
        v.value = a->number;
        next(a);
    } else if (op == NAME) {
        strcpy(v.name, a->name);
        next(a);
        /* A plain assignment need not evaluate the old variable. */
        v.value = a->token == '=' ? 0 : variable(a, v.name, evaluate);
    } else if (op == '(') {
        next(a);
        v = expression(a, 1, evaluate);
        if (a->token != ')') a->error = 1;
        else next(a);
        v.name[0] = '\0';
    } else {
        a->error = 1;
    }
    if (a->token == INC || a->token == DEC) {
        int increment = a->token == INC;
        assign(a, v.name, v.value + (increment ? UINT64_C(1) : UINT64_MAX), evaluate);
        next(a);
        v.name[0] = '\0';
    }
    --a->depth;
    return v;
}

static uint64_t binary(Arithmetic *a, int op, uint64_t l, uint64_t r, int evaluate)
{
    switch (op) {
    case '+': return l + r; case '-': return l - r; case '*': return l * r;
    case '/': case '%':
        if (!r) { if (evaluate) a->error = 1; return 0; }
        if (l == (UINT64_C(1) << 63) && r == UINT64_MAX)
            return op == '/' ? l : 0;
        return op == '/' ? (uint64_t)((int64_t)l / (int64_t)r) : (uint64_t)((int64_t)l % (int64_t)r);
    case SHL: return l << (r & 63); case SHR: return (uint64_t)((int64_t)l >> (r & 63));
    case '&': return l & r; case '^': return l ^ r; case '|': return l | r;
    case AND: return l && r; case OR: return l || r;
    case EQ: return l == r; case NE: return l != r;
    case '<': return (int64_t)l < (int64_t)r; case '>': return (int64_t)l > (int64_t)r;
    case LE: return (int64_t)l <= (int64_t)r; case GE: return (int64_t)l >= (int64_t)r;
    case POW: {
        if ((int64_t)r < 0) { if (evaluate) a->error = 1; return 0; }
        uint64_t result = 1;
        while (r) { if (r & 1) result *= l; l *= l; r >>= 1; }
        return result;
    }
    case ',': case '=': return r;
    default: a->error = 1; return 0;
    }
}

static Value expression(Arithmetic *a, int minimum, int evaluate)
{
    Value left = {0, ""};
    if (++a->depth > VOISH_MAX_CALL_DEPTH) { a->error = 1; --a->depth; return left; }
    left = unary(a, evaluate);
    while (!a->error && precedence(a->token) >= minimum) {
        int op = a->token, prec = precedence(op);
        next(a);
        if (op == '?') {
            Value yes = expression(a, 1, evaluate && left.value != 0);
            if (a->token != ':') { a->error = 1; break; }
            next(a);
            Value no = expression(a, 2, evaluate && left.value == 0);
            left.value = left.value ? yes.value : no.value;
        } else {
            int run_rhs = evaluate && !(op == AND && !left.value) && !(op == OR && left.value);
            Value right = expression(a, prec + (prec == 2 || op == POW ? 0 : 1), run_rhs);
            int action = op;
            switch (op) {
            case ADDSET: action = '+'; break; case SUBSET: action = '-'; break;
            case MULSET: action = '*'; break; case DIVSET: action = '/'; break;
            case MODSET: action = '%'; break; case LSET: action = SHL; break;
            case RSET: action = SHR; break; case ASET: action = '&'; break;
            case XSET: action = '^'; break; case OSET: action = '|'; break;
            }
            left.value = binary(a, action, left.value, right.value, evaluate);
            if (prec == 2) assign(a, left.name, left.value, evaluate);
        }
        left.name[0] = '\0';
    }
    --a->depth;
    return left;
}

long long voish_eval_arith(const char *text, int *error)
{
    Arithmetic a = {.p = text ? text : ""};
    next(&a);
    Value v = {0, ""};
    if (a.token) v = expression(&a, 1, 1);
    if (a.token) a.error = 1;
    if (error) *error = a.error;
    return (long long)(int64_t)v.value;
}
