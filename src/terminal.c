#define _POSIX_C_SOURCE 200809L
#include "voish.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static struct termios saved_termios;
static volatile sig_atomic_t raw_mode_active = 0;
static int atexit_registered = 0;

static unsigned char rbuf[256];
static size_t rbuf_pos = 0;
static size_t rbuf_len = 0;

void terminal_restore_tty(void)
{
    if (raw_mode_active && voish_tty_fd >= 0) {
        const char *seq = "\033[?2004l";
        ssize_t unused = write(STDOUT_FILENO, seq, 8);
        (void)unused;
        (void)tcsetattr(voish_tty_fd, TCSANOW, &saved_termios);
        raw_mode_active = 0;
    }
}

void terminal_init_tty(void)
{
    if (isatty(STDIN_FILENO)) {
        voish_tty_fd = STDIN_FILENO;
    } else if (isatty(STDERR_FILENO)) {
        voish_tty_fd = STDERR_FILENO;
    } else {
        voish_tty_fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    }

    if (!atexit_registered) {
        atexit(terminal_restore_tty);
        atexit_registered = 1;
    }
}

static size_t utf8_prev_char(const char *buf, size_t cur)
{
    if (cur == 0)
        return 0;
    --cur;
    while (cur > 0 && (((unsigned char)buf[cur]) & 0xC0) == 0x80)
        --cur;
    return cur;
}

static size_t utf8_next_char(const char *buf, size_t len, size_t cur)
{
    if (cur >= len)
        return len;
    ++cur;
    while (cur < len && (((unsigned char)buf[cur]) & 0xC0) == 0x80)
        ++cur;
    return cur;
}

static void redraw(const char *prompt, const char *buf, size_t cursor)
{
    printf("\r\033[2K%s%s\r%s", prompt, buf, prompt);
    if (cursor > 0)
        fwrite(buf, 1, cursor, stdout);
    fflush(stdout);
}

static int add_char(char *buf, size_t *len, size_t *cur, char c)
{
    if (*len >= VOISH_MAX_INPUT - 1)
        return -1;
    memmove(buf + *cur + 1, buf + *cur, *len - *cur + 1);
    buf[*cur] = c;
    ++*cur;
    ++*len;
    return 0;
}

static int read_one(unsigned char *c)
{
    if (rbuf_pos < rbuf_len) {
        *c = rbuf[rbuf_pos++];
        return 1;
    }
    for (;;) {
        /* The next command owns input after Enter. */
        ssize_t n = read(STDIN_FILENO, rbuf, 1);
        if (n > 0) {
            rbuf_pos = 1;
            rbuf_len = (size_t)n;
            *c = rbuf[0];
            return 1;
        }
        if (n == 0)
            return 0;
        if (errno == EINTR) {
            if (voish_interrupted)
                return -1;
            if (voish_sigchld) {
                voish_sigchld = 0;
                jobs_reap();
            }
            continue;
        }
        return -1;
    }
}

static int read_one_timeout(unsigned char *c, int timeout_ms)
{
    if (rbuf_pos < rbuf_len) {
        *c = rbuf[rbuf_pos++];
        return 1;
    }
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;

    int pr = poll(&pfd, 1, timeout_ms);
    if (pr <= 0)
        return 0;
    return read_one(c);
}

static void paste_input(char *buf, size_t *len, size_t *cur)
{
    static const unsigned char end[] = {27, '[', '2', '0', '1', '~'};
    unsigned char match[sizeof(end)];
    size_t m = 0;

    while (*len < VOISH_MAX_INPUT - 1) {
        unsigned char c;
        if (read_one(&c) != 1)
            break;
        if (c == end[m]) {
            match[m++] = c;
            if (m == sizeof(end))
                break;
            continue;
        }
        for (size_t i = 0; i < m; i++) {
            unsigned char x = match[i];
            if (x == '\r') x = '\n';
            if ((x >= 32 && x != 127) || x == '\n' || x == '\t')
                (void)add_char(buf, len, cur, (char)x);
        }
        m = 0;
        if (c == 27) {
            match[m++] = c;
            continue;
        }
        unsigned char x = (c == '\r') ? '\n' : c;
        if ((x >= 32 && x != 127) || x == '\n' || x == '\t')
            (void)add_char(buf, len, cur, (char)x);
    }

    for (size_t i = 0; i < m && m < sizeof(end); i++) {
        unsigned char x = match[i];
        if (x == '\r') x = '\n';
        if ((x >= 32 && x != 127) || x == '\n' || x == '\t')
            (void)add_char(buf, len, cur, (char)x);
    }
}

char *terminal_readline(const char *prompt, VoishHistory *history)
{
    if (!isatty(STDIN_FILENO)) {
        char *line = NULL;
        size_t cap = 0;
        ssize_t n = getline(&line, &cap, stdin);
        if (n < 0) {
            free(line);
            return NULL;
        }
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        return line;
    }

    if (voish_tty_fd < 0)
        terminal_init_tty();

    struct termios raw;
    if (tcgetattr(STDIN_FILENO, &saved_termios) == -1)
        return NULL;
    raw = saved_termios;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) == -1)
        return NULL;
    raw_mode_active = 1;

    char *buf = calloc(VOISH_MAX_INPUT, 1);
    if (!buf) {
        terminal_restore_tty();
        return NULL;
    }

    rbuf_pos = rbuf_len = 0;
    size_t len = 0, cur = 0, hpos = history ? history->count : 0;
    fputs("\033[?2004h", stdout);
    fputs(prompt, stdout);
    fflush(stdout);

    for (;;) {
        unsigned char c;
        int r = read_one(&c);
        if (r <= 0) {
            if (voish_interrupted) {
                voish_last_status = 130;
                fputs("^C\n", stdout);
                free(buf);
                buf = NULL;
            } else {
                free(buf);
                buf = NULL;
            }
            break;
        }

        if (c == 27) {
            unsigned char a;
            if (read_one_timeout(&a, 25) != 1)
                continue;
            if (a == '[') {
                unsigned char b;
                if (read_one_timeout(&b, 25) != 1)
                    continue;
                if (b == 'A' && history && hpos > 0) {
                    const char *s = history->items[--hpos];
                    size_t n = strlen(s);
                    if (n < VOISH_MAX_INPUT) {
                        memcpy(buf, s, n + 1);
                        len = cur = n;
                        redraw(prompt, buf, cur);
                    }
                } else if (b == 'B' && history && hpos < history->count) {
                    ++hpos;
                    if (hpos == history->count) {
                        buf[0] = '\0';
                        len = cur = 0;
                    } else {
                        const char *s = history->items[hpos];
                        size_t n = strlen(s);
                        if (n < VOISH_MAX_INPUT) {
                            memcpy(buf, s, n + 1);
                            len = cur = n;
                        }
                    }
                    redraw(prompt, buf, cur);
                } else if (b == 'C' && cur < len) {
                    cur = utf8_next_char(buf, len, cur);
                    redraw(prompt, buf, cur);
                } else if (b == 'D' && cur > 0) {
                    cur = utf8_prev_char(buf, cur);
                    redraw(prompt, buf, cur);
                } else if (b == 'H') {
                    cur = 0;
                    redraw(prompt, buf, cur);
                } else if (b == 'F') {
                    cur = len;
                    redraw(prompt, buf, cur);
                } else if (b >= '0' && b <= '9') {
                    unsigned int code = (unsigned int)(b - '0');
                    unsigned char ch = 0;
                    while (read_one_timeout(&ch, 25) == 1) {
                        if (ch >= '0' && ch <= '9') {
                            code = code * 10 + (unsigned int)(ch - '0');
                        } else {
                            break;
                        }
                    }
                    if (ch == '~') {
                        if (code == 200) {
                            paste_input(buf, &len, &cur);
                            redraw(prompt, buf, cur);
                        } else if (code == 3 && cur < len) {
                            size_t next = utf8_next_char(buf, len, cur);
                            size_t drop = next - cur;
                            memmove(buf + cur, buf + next, len - next + 1);
                            len -= drop;
                            redraw(prompt, buf, cur);
                        } else if (code == 1 || code == 7) {
                            cur = 0;
                            redraw(prompt, buf, cur);
                        } else if (code == 4 || code == 8) {
                            cur = len;
                            redraw(prompt, buf, cur);
                        }
                    }
                }
            } else if (a == 'O') {
                unsigned char b;
                if (read_one_timeout(&b, 25) == 1) {
                    if (b == 'H') {
                        cur = 0;
                        redraw(prompt, buf, cur);
                    } else if (b == 'F') {
                        cur = len;
                        redraw(prompt, buf, cur);
                    }
                }
            }
            continue;
        }

        if (c == '\r' || c == '\n') {
            buf[len] = '\0';
            fputc('\n', stdout);
            break;
        }
        if (c == 3) {
            voish_interrupted = 1;
            voish_last_status = 130;
            fputs("^C\n", stdout);
            free(buf);
            buf = NULL;
            break;
        }
        if (c == 4) {
            if (len == 0) {
                fputc('\n', stdout);
                free(buf);
                buf = NULL;
                break;
            }
            if (cur < len) {
                size_t next = utf8_next_char(buf, len, cur);
                size_t drop = next - cur;
                memmove(buf + cur, buf + next, len - next + 1);
                len -= drop;
                redraw(prompt, buf, cur);
            }
            continue;
        }
        if (c == 1) {
            cur = 0;
            redraw(prompt, buf, cur);
            continue;
        }
        if (c == 5) {
            cur = len;
            redraw(prompt, buf, cur);
            continue;
        }
        if (c == 2 && cur > 0) {
            cur = utf8_prev_char(buf, cur);
            redraw(prompt, buf, cur);
            continue;
        }
        if (c == 6 && cur < len) {
            cur = utf8_next_char(buf, len, cur);
            redraw(prompt, buf, cur);
            continue;
        }
        if (c == 11 && cur < len) {
            len = cur;
            buf[len] = '\0';
            redraw(prompt, buf, cur);
            continue;
        }
        if (c == 21 && cur > 0) {
            memmove(buf, buf + cur, len - cur + 1);
            len -= cur;
            cur = 0;
            redraw(prompt, buf, cur);
            continue;
        }
        if (c == 23 && cur > 0) {
            size_t start = cur;
            while (start > 0 && (buf[start - 1] == ' ' || buf[start - 1] == '\t'))
                --start;
            while (start > 0 && buf[start - 1] != ' ' && buf[start - 1] != '\t')
                --start;
            memmove(buf + start, buf + cur, len - cur + 1);
            len -= (cur - start);
            cur = start;
            redraw(prompt, buf, cur);
            continue;
        }
        if (c == 12) {
            fputs("\033[2J\033[H", stdout);
            redraw(prompt, buf, cur);
            continue;
        }
        if (c == '\t') {
            completion_complete(buf, &len, &cur, VOISH_MAX_INPUT);
            redraw(prompt, buf, cur);
            continue;
        }
        if ((c == 127 || c == 8) && cur > 0) {
            size_t prev = utf8_prev_char(buf, cur);
            size_t drop = cur - prev;
            memmove(buf + prev, buf + cur, len - cur + 1);
            cur = prev;
            len -= drop;
            redraw(prompt, buf, cur);
            continue;
        }
        if (c >= 32 && c != 127 && add_char(buf, &len, &cur, (char)c) == 0)
            redraw(prompt, buf, cur);
    }

    terminal_restore_tty();
    if (voish_interrupted) {
        free(buf);
        return NULL;
    }
    return buf;
}
