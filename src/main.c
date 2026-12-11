#include "voish.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

volatile sig_atomic_t voish_interrupted = 0;
volatile sig_atomic_t voish_sigchld = 0;
int voish_last_status = 0;
int voish_interactive = 0;
int voish_login = 0;
pid_t voish_shell_pgid = 0;
pid_t voish_main_pid = 0;
pid_t voish_last_bg_pid = 0;
int voish_tty_fd = -1;
int voish_script_argc = 0;
char **voish_script_argv = NULL;
int voish_script_argv_owned = 0;
int voish_syntax_error = 0;
int voish_syntax_error_fatal = 1;

int voish_opt_errexit = 0;
int voish_opt_nounset = 0;
int voish_opt_xtrace = 0;
int voish_opt_pipefail = 0;
int voish_unbound_error = 0;
int voish_runtime_error = 0;
int voish_cmdsub_status = 0;

int voish_func_depth = 0;
int voish_returning = 0;
int voish_return_status = 0;
int voish_loop_depth = 0;
int voish_loop_break = 0;
int voish_loop_continue = 0;
int voish_source_depth = 0;

static void ensure_standard_fds(void)
{
    for (int fd = 0; fd <= 2; ++fd) {
        if (fcntl(fd, F_GETFL) == -1 && errno == EBADF) {
            int nfd = open("/dev/null", fd == 0 ? O_RDONLY : O_WRONLY);
            if (nfd >= 0 && nfd != fd) {
                (void)dup2(nfd, fd);
                close(nfd);
            }
        }
    }
}

static void on_sigint(int sig)
{
    (void)sig;
    voish_interrupted = 1;
}

static void on_sigchld(int sig)
{
    (void)sig;
    voish_sigchld = 1;
}

static void on_fatal_term(int sig)
{
    terminal_restore_tty();
    signal(sig, SIG_DFL);
    raise(sig);
}

static int set_signal_handlers(int interactive)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = interactive ? on_sigint : SIG_DFL;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1)
        return -1;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigchld;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGCHLD, &sa, NULL) == -1)
        return -1;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_fatal_term;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    (void)sigaction(SIGHUP, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);

    if (interactive) {
        signal(SIGQUIT, SIG_IGN);
        signal(SIGTSTP, SIG_IGN);
        signal(SIGTTIN, SIG_IGN);
        signal(SIGTTOU, SIG_IGN);
    } else {
        signal(SIGQUIT, SIG_DFL);
        signal(SIGTSTP, SIG_DFL);
        signal(SIGTTIN, SIG_DFL);
        signal(SIGTTOU, SIG_DFL);
    }
    return 0;
}

static void run_login_profiles(VoishHistory *history, int *should_exit)
{
    /* Profiles may use syntax Voish does not parse yet; source them best-effort. */
    voish_syntax_error_fatal = 0;

    if (access("/etc/profile", R_OK) == 0)
        (void)shell_run_file("/etc/profile", history, should_exit);

    const char *home = getenv("HOME");
    if (!*should_exit && home && *home) {
        char path[4096];
        int n = snprintf(path, sizeof(path), "%s/.profile", home);
        if (n > 0 && (size_t)n < sizeof(path) && access(path, R_OK) == 0)
            (void)shell_run_file(path, history, should_exit);
    }

    voish_syntax_error_fatal = 1;
    voish_syntax_error = 0;
}

static void cleanup_runtime(VoishHistory *history)
{
    voish_run_exit_trap(history);
    voish_state_destroy();
    shell_functions_destroy();
    jobs_destroy();
    voish_vars_destroy();
}

int main(int argc, char **argv)
{
    ensure_standard_fds();

    int command_mode = 0;
    const char *command = NULL;
    int argi = 1;

    voish_main_pid = getpid();
    voish_script_argc = 1;
    voish_script_argv = argv;
    voish_script_argv_owned = 0;

    if (argv[0] && argv[0][0] == '-')
        voish_login = 1;

    while (argi < argc) {
        if (!strcmp(argv[argi], "--version")) {
            puts("voish " VOISH_VERSION);
            return 0;
        } else if (!strcmp(argv[argi], "--help")) {
            puts("usage: voish [-il] [-c command | script] [--version]");
            return 0;
        } else if (!strcmp(argv[argi], "-l") ||
                   !strcmp(argv[argi], "--login")) {
            voish_login = 1;
        } else if (!strcmp(argv[argi], "-i")) {
            voish_interactive = 1;
        } else if (!strcmp(argv[argi], "-c")) {
            if (argi + 1 >= argc) {
                fprintf(stderr, "voish: -c requires a command\n");
                return 2;
            }
            command_mode = 1;
            command = argv[++argi];
            argi++;
            break;
        } else if (!strcmp(argv[argi], "--")) {
            argi++;
            break;
        } else if (argv[argi][0] == '-' && argv[argi][1] != '\0') {
            fprintf(stderr, "voish: invalid option: %s\n", argv[argi]);
            return 2;
        } else {
            break;
        }
        argi++;
    }

    jobs_init();

    if (command_mode) {
        if (argi < argc) {
            voish_script_argc = argc - argi;
            voish_script_argv = &argv[argi];
            voish_script_argv_owned = 0;
        }
        if (set_signal_handlers(voish_interactive) == -1) {
            perror("voish: sigaction");
            jobs_destroy();
            return 1;
        }
        VoishHistory history;
        memset(&history, 0, sizeof(history));
        history.max_entries = VOISH_MAX_HISTORY;
        int should_exit = 0;
        if (voish_login)
            run_login_profiles(&history, &should_exit);
        if (voish_interactive && !should_exit)
            shell_load_config(&history, &should_exit);
        if (!should_exit)
            (void)shell_run_text(command, &history, &should_exit);
        cleanup_runtime(&history);
        return voish_last_status;
    }

    if (argi < argc) {
        voish_script_argc = argc - argi;
        voish_script_argv = &argv[argi];
        voish_script_argv_owned = 0;
        if (set_signal_handlers(0) == -1) {
            perror("voish: sigaction");
            jobs_destroy();
            return 1;
        }
        VoishHistory history;
        memset(&history, 0, sizeof(history));
        history.max_entries = VOISH_MAX_HISTORY;
        int should_exit = 0;
        if (voish_login)
            run_login_profiles(&history, &should_exit);
        if (!should_exit)
            (void)shell_run_file(argv[argi], &history, &should_exit);
        cleanup_runtime(&history);
        return voish_last_status;
    }

    voish_interactive = voish_interactive ||
        (isatty(STDIN_FILENO) && isatty(STDOUT_FILENO));

    if (set_signal_handlers(voish_interactive) == -1) {
        perror("voish: sigaction");
        jobs_destroy();
        return 1;
    }

    if (voish_interactive)
        terminal_init_tty();
    if (voish_interactive)
        shell_init_cache();

    if (voish_login) {
        VoishHistory boot_hist;
        memset(&boot_hist, 0, sizeof(boot_hist));
        boot_hist.max_entries = VOISH_MAX_HISTORY;
        int should_exit = 0;
        run_login_profiles(&boot_hist, &should_exit);
        if (should_exit) {
            cleanup_runtime(&boot_hist);
            return voish_last_status;
        }
    }

    shell_loop();
    cleanup_runtime(NULL);
    return voish_last_status;
}
