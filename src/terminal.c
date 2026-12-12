#define _XOPEN_SOURCE 700
#include "voish.h"

#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>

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

typedef struct {
    size_t row, col;
} ScreenPos;

typedef struct {
    size_t columns, height, top, cursor_row, cursor_col;
} EditorScreen;

typedef struct {
    ScreenPos pos;
    size_t columns, top, height;
    int paint;
} Layout;

static void screen_size(size_t *columns, size_t *height)
{
    struct winsize ws;
    *columns = 80;
    *height = 24;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0) {
        if (ws.ws_col) *columns = ws.ws_col;
        if (ws.ws_row) *height = ws.ws_row;
    }
}

static void layout_newline(Layout *l)
{
    ++l->pos.row;
    l->pos.col = 0;
    if (l->paint && l->pos.row > l->top &&
        l->pos.row < l->top + l->height)
        fputs("\r\n", stdout);
}

static void layout_glyph(Layout *l, const char *s, size_t n, size_t width)
{
    /* Make wrapping explicit, including the right-margin pending-wrap state. */
    if (width && l->pos.col + width > l->columns)
        layout_newline(l);
    if (l->paint && l->pos.row >= l->top &&
        l->pos.row < l->top + l->height)
        fwrite(s, 1, n, stdout);
    l->pos.col += width;
}

static ScreenPos layout_position(const Layout *l)
{
    ScreenPos p = l->pos;
    if (p.col == l->columns) {
        ++p.row;
        p.col = 0;
    }
    return p;
}

/* Byte offsets belong to the buffer; display columns belong to the terminal.
 * The same walk measures and paints, so tabs/wide characters cannot drift. */
static void layout_text(Layout *l, const char *s, size_t cursor,
                        ScreenPos *at_cursor, int prompt)
{
    size_t n = strlen(s);
    for (size_t i = 0; i < n;) {
        if (at_cursor && i == cursor)
            *at_cursor = layout_position(l);
        unsigned char c = (unsigned char)s[i];
        if (prompt && c == 27 && i + 1 < n) {
            size_t end = i + 2;
            if (s[i + 1] == '[') {
                while (end < n && !((unsigned char)s[end] >= 0x40 &&
                                      (unsigned char)s[end] <= 0x7e)) ++end;
                if (end < n) ++end;
            } else if (s[i + 1] == ']') {
                while (end < n && s[end] != '\a' &&
                       !(s[end] == 27 && end + 1 < n && s[end + 1] == '\\')) ++end;
                if (end < n) end += s[end] == '\a' ? 1 : 2;
            }
            /* Preserve prompt styling even when its first rows are offscreen. */
            if (l->paint) fwrite(s + i, 1, end - i, stdout);
            i = end;
        } else if (c == '\n') {
            layout_newline(l);
            ++i;
        } else if (c == '\t') {
            if (l->pos.col == l->columns)
                layout_newline(l);
            size_t count = 8 - (l->pos.col % 8);
            for (size_t j = 0; j < count; ++j)
                layout_glyph(l, " ", 1, 1);
            ++i;
        } else if (c < 32 || c == 127) {
            char visible[2] = {'^', c == 127 ? '?' : (char)(c + 64)};
            layout_glyph(l, visible, 1, 1);
            layout_glyph(l, visible + 1, 1, 1);
            ++i;
        } else {
            wchar_t wc;
            mbstate_t state = {0};
            size_t used = c < 128 ? 1 : mbrtowc(&wc, s + i, n - i, &state);
            int width = c < 128 ? 1 :
                (used == (size_t)-1 || used == (size_t)-2 ? -1 : wcwidth(wc));
            if (width < 0 || (size_t)width > l->columns) {
                layout_glyph(l, "?", 1, 1);
                ++i;
            } else {
                if (width && l->pos.col + (size_t)width > l->columns) {
                    layout_newline(l);
                    if (at_cursor && i == cursor)
                        *at_cursor = layout_position(l);
                }
                layout_glyph(l, s + i, used, (size_t)width);
                i += used;
            }
        }
    }
    if (at_cursor && cursor == n)
        *at_cursor = layout_position(l);
}

static void screen_move(EditorScreen *screen, size_t row, size_t col)
{
    if (row == screen->cursor_row && col == screen->cursor_col)
        return;
    if (row == screen->cursor_row) {
        if (col < screen->cursor_col)
            printf("\033[%zuD", screen->cursor_col - col);
        else
            printf("\033[%zuC", col - screen->cursor_col);
        screen->cursor_col = col;
        return;
    }
    fputc('\r', stdout); /* Also cancel delayed autowrap. */
    if (row < screen->cursor_row)
        printf("\033[%zuA", screen->cursor_row - row);
    else if (row > screen->cursor_row)
        printf("\033[%zuB", row - screen->cursor_row);
    if (col) printf("\033[%zuC", col);
    screen->cursor_row = row;
    screen->cursor_col = col;
}

static void redraw(EditorScreen *screen, const char *prompt, const char *buf,
                   size_t cursor, int changed)
{
    size_t columns, height;
    screen_size(&columns, &height);
    Layout l = {.columns = columns};
    ScreenPos target = {0, 0};
    layout_text(&l, prompt, 0, NULL, 1);
    layout_text(&l, buf, cursor, &target, 0);
    ScreenPos end = layout_position(&l);
    size_t top = screen->top;
    if (target.row < top) top = target.row;
    else if (target.row - top >= height) top = target.row - height + 1;
    if (end.row + 1 <= height) top = 0;
    if (!changed && columns == screen->columns && height == screen->height &&
        top == screen->top) {
        screen_move(screen, target.row - top, target.col);
        fflush(stdout);
        return;
    }

    /* Return to the edit origin, erase stale rows, and paint the viewport once.
     * The origin may scroll upwards; relative coordinates remain valid. */
    screen_move(screen, 0, 0);
    fputc('\r', stdout);
    fputs("\033[J", stdout);
    l = (Layout){.columns = columns, .top = top, .height = height, .paint = 1};
    layout_text(&l, prompt, 0, NULL, 1);
    layout_text(&l, buf, cursor, NULL, 0);
    ScreenPos painted_end = layout_position(&l);
    /* Materialize a final pending wrap only when that row is visible. */
    if (l.pos.col == columns && painted_end.row >= top &&
        painted_end.row < top + height)
        fputs("\r\n", stdout);
    size_t last = end.row - top;
    if (last >= height) last = height - 1;
    screen->cursor_row = last;
    /* Painting can finish at a pending right margin. Normalize it before using
     * the lightweight relative-motion path for subsequent arrow repeats. */
    fputc('\r', stdout);
    screen->cursor_col = 0;
    screen->columns = columns;
    screen->height = height;
    screen->top = top;
    screen_move(screen, target.row - top, target.col);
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

    /* Even at capacity, drain through the terminator: remaining paste must
     * never become key presses or execute as typeahead. */
    int previous_cr = 0;
    while (1) {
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
        if (c == '\n' && previous_cr) {
            previous_cr = 0;
            continue;
        }
        previous_cr = c == '\r';
        unsigned char x = previous_cr ? '\n' : c;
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

/* Consume a complete CSI/SS3 sequence, including unsupported modifiers.
 * Never let its remaining bytes leak into the command buffer. */
static int read_key(unsigned char *final, unsigned int *code)
{
    unsigned char c;
    if (read_one_timeout(&c, 25) != 1 || (c != '[' && c != 'O'))
        return 0;
    *code = 0;
    int first_parameter = 1;
    for (;;) {
        if (read_one_timeout(&c, 25) != 1) return 0;
        if (c >= 0x40 && c <= 0x7e) {
            *final = c;
            return 1;
        }
        if (c < 0x20 || c > 0x3f) return 0;
        if (c == ';' || c == ':') first_parameter = 0;
        else if (first_parameter && c >= '0' && c <= '9') {
            if (*code > 1000) first_parameter = 0;
            else *code = *code * 10 + (unsigned int)(c - '0');
        }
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
    /* Character widths are local to the interactive editor, not script parsing. */
    locale_t utf8_locale = newlocale(LC_CTYPE_MASK, "", (locale_t)0);
    locale_t old_locale = (locale_t)0;
    if (utf8_locale) old_locale = uselocale(utf8_locale);
    EditorScreen screen = {0};
    fputs("\033[?2004h", stdout);
    redraw(&screen, prompt, buf, cur, 1);

    for (;;) {
        unsigned char c;
        int r = read_one(&c);
        if (r <= 0) {
            if (voish_interrupted) {
                voish_last_status = 130;
                redraw(&screen, prompt, buf, len, 0);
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
            unsigned char b;
            unsigned int code;
            if (read_key(&b, &code)) {
                if (b == 'A' && history && hpos > 0) {
                    const char *s = history->items[--hpos];
                    size_t n = strlen(s);
                    if (n < VOISH_MAX_INPUT) {
                        memcpy(buf, s, n + 1);
                        len = cur = n;
                        redraw(&screen, prompt, buf, cur, 1);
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
                    redraw(&screen, prompt, buf, cur, 1);
                } else if (b == 'C' && cur < len) {
                    cur = utf8_next_char(buf, len, cur);
                    redraw(&screen, prompt, buf, cur, 0);
                } else if (b == 'D' && cur > 0) {
                    cur = utf8_prev_char(buf, cur);
                    redraw(&screen, prompt, buf, cur, 0);
                } else if (b == 'H') {
                    cur = 0;
                    redraw(&screen, prompt, buf, cur, 0);
                } else if (b == 'F') {
                    cur = len;
                    redraw(&screen, prompt, buf, cur, 0);
                } else if (b == '~') {
                    if (code == 200) {
                        paste_input(buf, &len, &cur);
                        redraw(&screen, prompt, buf, cur, 1);
                    } else if (code == 3 && cur < len) {
                        size_t next = utf8_next_char(buf, len, cur);
                        size_t drop = next - cur;
                        memmove(buf + cur, buf + next, len - next + 1);
                        len -= drop;
                        redraw(&screen, prompt, buf, cur, 1);
                    } else if (code == 1 || code == 7) {
                        cur = 0;
                        redraw(&screen, prompt, buf, cur, 0);
                    } else if (code == 4 || code == 8) {
                        cur = len;
                        redraw(&screen, prompt, buf, cur, 0);
                    }
                }
            }
            continue;
        }

        if (c == '\r' || c == '\n') {
            buf[len] = '\0';
            redraw(&screen, prompt, buf, len, 0);
            fputc('\n', stdout);
            break;
        }
        if (c == 3) {
            voish_interrupted = 1;
            voish_last_status = 130;
            redraw(&screen, prompt, buf, len, 0);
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
                redraw(&screen, prompt, buf, cur, 1);
            }
            continue;
        }
        if (c == 1) {
            cur = 0;
            redraw(&screen, prompt, buf, cur, 0);
            continue;
        }
        if (c == 5) {
            cur = len;
            redraw(&screen, prompt, buf, cur, 0);
            continue;
        }
        if (c == 2 && cur > 0) {
            cur = utf8_prev_char(buf, cur);
            redraw(&screen, prompt, buf, cur, 0);
            continue;
        }
        if (c == 6 && cur < len) {
            cur = utf8_next_char(buf, len, cur);
            redraw(&screen, prompt, buf, cur, 0);
            continue;
        }
        if (c == 11 && cur < len) {
            len = cur;
            buf[len] = '\0';
            redraw(&screen, prompt, buf, cur, 1);
            continue;
        }
        if (c == 21 && cur > 0) {
            memmove(buf, buf + cur, len - cur + 1);
            len -= cur;
            cur = 0;
            redraw(&screen, prompt, buf, cur, 1);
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
            redraw(&screen, prompt, buf, cur, 1);
            continue;
        }
        if (c == 12) {
            fputs("\033[2J\033[H", stdout);
            screen.cursor_row = screen.cursor_col = 0;
            redraw(&screen, prompt, buf, cur, 1);
            continue;
        }
        if (c == '\t') {
            /* Completion may print a list: give it a fresh origin below input. */
            redraw(&screen, prompt, buf, len, 0);
            if (completion_complete(buf, &len, &cur, VOISH_MAX_INPUT)) {
                screen.cursor_row = screen.cursor_col = 0;
                screen.top = 0;
            }
            redraw(&screen, prompt, buf, cur, 1);
            continue;
        }
        if ((c == 127 || c == 8) && cur > 0) {
            size_t prev = utf8_prev_char(buf, cur);
            size_t drop = cur - prev;
            memmove(buf + prev, buf + cur, len - cur + 1);
            cur = prev;
            len -= drop;
            redraw(&screen, prompt, buf, cur, 1);
            continue;
        }
        if (c >= 32 && c != 127 && add_char(buf, &len, &cur, (char)c) == 0)
            redraw(&screen, prompt, buf, cur, 1);
    }

    if (utf8_locale) {
        (void)uselocale(old_locale);
        freelocale(utf8_locale);
    }
    terminal_restore_tty();
    if (voish_interrupted) {
        free(buf);
        return NULL;
    }
    return buf;
}
