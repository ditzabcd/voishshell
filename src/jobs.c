#define _POSIX_C_SOURCE 200809L
#include "voish.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static VoishJob job_table[VOISH_MAX_JOBS];
static int job_used[VOISH_MAX_JOBS];
static int job_notified[VOISH_MAX_JOBS];

void jobs_init(void)
{
    memset(job_table, 0, sizeof(job_table));
    memset(job_used, 0, sizeof(job_used));
    memset(job_notified, 0, sizeof(job_notified));
}

static void free_job_slot(int idx)
{
    if (!job_used[idx])
        return;
    free(job_table[idx].pids);
    free(job_table[idx].command);
    memset(&job_table[idx], 0, sizeof(VoishJob));
    job_used[idx] = 0;
    job_notified[idx] = 0;
}

void jobs_destroy(void)
{
    for (int i = 0; i < VOISH_MAX_JOBS; ++i)
        free_job_slot(i);
}

int jobs_add(pid_t pgid, const pid_t *pids, int num_pids,
             JobState state, const char *command)
{
    int slot = -1;
    int max_id = 0;

    for (int i = 0; i < VOISH_MAX_JOBS; ++i) {
        if (job_used[i]) {
            if (job_table[i].id > max_id)
                max_id = job_table[i].id;
        } else if (slot == -1) {
            slot = i;
        }
    }

    if (slot == -1) {
        fprintf(stderr, "voish: job table full\n");
        return -1;
    }

    pid_t *pcopy = malloc((size_t)num_pids * sizeof(pid_t));
    char *ccopy = strdup(command ? command : "");
    if (!pcopy || !ccopy) {
        free(pcopy);
        free(ccopy);
        return -1;
    }

    int alive = 0;
    for (int i = 0; i < num_pids; ++i) {
        pcopy[i] = pids[i];
        if (pids[i] > 0)
            ++alive;
    }

    job_table[slot].id = max_id + 1;
    job_table[slot].pgid = pgid;
    job_table[slot].pids = pcopy;
    job_table[slot].num_pids = num_pids;
    job_table[slot].alive_count = alive;
    job_table[slot].state = state;
    job_table[slot].command = ccopy;
    job_table[slot].last_pid = num_pids ? pids[num_pids - 1] : 0;
    job_used[slot] = 1;
    job_notified[slot] = (state == JOB_STOPPED) ? 1 : 0;

    return job_table[slot].id;
}

void jobs_update_pid(pid_t pid, int status)
{
    for (int i = 0; i < VOISH_MAX_JOBS; ++i) {
        if (!job_used[i])
            continue;
        VoishJob *j = &job_table[i];
        for (int k = 0; k < j->num_pids; ++k) {
            if (j->pids[k] == pid) {
                if (WIFSTOPPED(status)) {
                    j->state = JOB_STOPPED;
                    job_notified[i] = 0;
                } else if (WIFCONTINUED(status)) {
                    j->state = JOB_RUNNING;
                } else if (WIFEXITED(status) || WIFSIGNALED(status)) {
                    if (pid == j->last_pid)
                        j->last_status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
                    j->pids[k] = 0;
                    if (j->alive_count > 0)
                        --j->alive_count;
                    if (j->alive_count == 0) {
                        j->state = JOB_DONE;
                        job_notified[i] = 0;
                    }
                }
                return;
            }
        }
    }
}

int jobs_wait(pid_t pid)
{
    VoishJob *wanted = NULL;
    if (pid > 0) {
        for (int i = 0; i < VOISH_MAX_JOBS; ++i)
            if (job_used[i] && (job_table[i].last_pid == pid || job_table[i].pgid == pid)) {
                wanted = &job_table[i];
                break;
            }
        if (!wanted) return 127;
    }
    while (!wanted || wanted->alive_count > 0) {
        int st;
        pid_t w = waitpid(-1, &st, 0);
        if (w < 0) {
            if (errno == EINTR) continue;
            break;
        }
        jobs_update_pid(w, st);
    }
    int result = wanted ? wanted->last_status : 0;
    for (int i = 0; i < VOISH_MAX_JOBS; ++i)
        if (job_used[i] && job_table[i].state == JOB_DONE && (!wanted || wanted == &job_table[i]))
            free_job_slot(i);
    return result;
}

void jobs_reap(void)
{
    for (;;) {
        int st = 0;
        pid_t pid = waitpid(-1, &st, WNOHANG | WUNTRACED | WCONTINUED);
        if (pid <= 0)
            break;
        jobs_update_pid(pid, st);
    }
}

void jobs_notify(void)
{
    for (int i = 0; i < VOISH_MAX_JOBS; ++i) {
        if (!job_used[i])
            continue;
        VoishJob *j = &job_table[i];
        if (j->state == JOB_DONE) {
            fprintf(stderr, "[%d]+  Done                    %s\n",
                    j->id, j->command);
            free_job_slot(i);
        } else if (j->state == JOB_STOPPED && !job_notified[i]) {
            fprintf(stderr, "[%d]+  Stopped                 %s\n",
                    j->id, j->command);
            job_notified[i] = 1;
        }
    }
}

void jobs_print(void)
{
    for (int i = 0; i < VOISH_MAX_JOBS; ++i) {
        if (!job_used[i])
            continue;
        VoishJob *j = &job_table[i];
        const char *sstr = (j->state == JOB_RUNNING) ? "Running" :
                           (j->state == JOB_STOPPED) ? "Stopped" : "Done";
        printf("[%d]   %-24s%s\n", j->id, sstr, j->command);
        if (j->state == JOB_DONE)
            free_job_slot(i);
    }
}

VoishJob *jobs_find_by_id(int id)
{
    for (int i = 0; i < VOISH_MAX_JOBS; ++i) {
        if (job_used[i] && job_table[i].id == id)
            return &job_table[i];
    }
    return NULL;
}

VoishJob *jobs_most_recent(void)
{
    VoishJob *best = NULL;
    for (int i = 0; i < VOISH_MAX_JOBS; ++i) {
        if (job_used[i] && job_table[i].state != JOB_DONE) {
            if (!best || job_table[i].id > best->id)
                best = &job_table[i];
        }
    }
    return best;
}

int jobs_foreground(VoishJob *job, int cont)
{
    if (!job)
        return 1;

    int slot = (int)(job - job_table);
    if (voish_interactive && voish_tty_fd >= 0)
        (void)tcsetpgrp(voish_tty_fd, job->pgid);

    if (cont && job->state == JOB_STOPPED) {
        if (kill(-job->pgid, SIGCONT) == -1) {
            perror("kill (SIGCONT)");
            if (voish_interactive && voish_tty_fd >= 0)
                (void)tcsetpgrp(voish_tty_fd, voish_shell_pgid ? voish_shell_pgid : getpgrp());
            return 1;
        }
    }
    job->state = JOB_RUNNING;
    puts(job->command);
    fflush(stdout);

    int last_status = job->last_status;
    while (job->alive_count > 0) {
        int st = 0;
        pid_t w = waitpid(-job->pgid, &st, WUNTRACED);
        if (w == -1) {
            if (errno == EINTR)
                continue;
            if (errno == ECHILD) {
                job->alive_count = 0;
                break;
            }
            perror("waitpid");
            last_status = 1;
            break;
        }

        if (WIFSTOPPED(st)) {
            job->state = JOB_STOPPED;
            job_notified[slot] = 1;
            fprintf(stderr, "\n[%d]+  Stopped                 %s\n",
                    job->id, job->command);
            last_status = 128 + SIGTSTP;
            break;
        }

        if (WIFEXITED(st) || WIFSIGNALED(st)) {
            if (w == job->last_pid && WIFEXITED(st))
                last_status = WEXITSTATUS(st);
            else if (w == job->last_pid)
                last_status = 128 + WTERMSIG(st);

            for (int k = 0; k < job->num_pids; ++k) {
                if (job->pids[k] == w) {
                    job->pids[k] = 0;
                    if (job->alive_count > 0)
                        --job->alive_count;
                    break;
                }
            }
        }
    }

    if (voish_interactive && voish_tty_fd >= 0)
        (void)tcsetpgrp(voish_tty_fd, voish_shell_pgid ? voish_shell_pgid : getpgrp());

    if (job->alive_count == 0)
        free_job_slot(slot);

    return last_status;
}

int jobs_background(VoishJob *job, int cont)
{
    if (!job)
        return 1;

    job->state = JOB_RUNNING;
    if (cont) {
        if (kill(-job->pgid, SIGCONT) == -1) {
            perror("kill (SIGCONT)");
            return 1;
        }
    }
    printf("[%d]+ %s &\n", job->id, job->command);
    return 0;
}
