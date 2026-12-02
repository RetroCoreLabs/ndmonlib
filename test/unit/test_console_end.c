/*
 * test_console_end.c - the terminal of the standard console is closed, or Ctrl-C is typed: nothing
 * of the C library runs in the signal handler (no exit, no atexit function), a host that looks at
 * mon_console_stop_flag ends its session itself, and one that does not is ended by the signal.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "ndmon/mon_file_table.h"

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int s_note = -1;
static volatile sig_atomic_t s_ended_in_order;

static void at_exit_note(void)
{
    (void)!write(s_note, s_ended_in_order ? "o" : "x", 1);
}

static void host_handler(int sig)
{
    (void)sig;
    (void)!write(s_note, "h", 1);
    _exit(7);
}

static void nap(void)
{
    const struct timespec ts = {0, 10000000};
    (void)nanosleep(&ts, NULL);
}

/* The child: its own terminal is standard input, the console is installed on it. */
static void child(const char *slave, int looks, int own_handler)
{
    (void)setsid();
    const int fd = open(slave, O_RDWR);
    if (fd < 0)
    {
        _exit(99);
    }
    (void)ioctl(fd, TIOCSCTTY, 0);
    (void)dup2(fd, 0);
    (void)atexit(at_exit_note);
    if (own_handler)
    {
        (void)signal(SIGHUP, host_handler);
    }
    volatile int *stop = looks ? mon_console_stop_flag() : NULL;
    mon_install_stdio_console();
    (void)!write(s_note, "r", 1);
    for (int i = 0; i < 1000; i++)
    {
        if (stop && *stop)
        {
            s_ended_in_order = 1;
            exit(0);
        }
        nap();
    }
    _exit(98);
}

/* Runs one case; note receives what the child wrote. Returns the wait status. */
static int run(int looks, int own_handler, int sig, char *note, size_t max)
{
    int pipe_fd[2];
    int status = -1;
    size_t n = 0;
    const int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0 || pipe(pipe_fd) != 0)
    {
        perror("pty");
        exit(1);
    }
    const char *slave = ptsname(master);
    (void)fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0)
    {
        close(master);
        close(pipe_fd[0]);
        s_note = pipe_fd[1];
        child(slave, looks, own_handler);
    }
    close(pipe_fd[1]);
    char c = 0;
    (void)!read(pipe_fd[0], &c, 1); /* "r": the console is installed */
    if (sig == SIGHUP)
    {
        close(master); /* as a window is closed: the kernel sends SIGHUP */
    }
    else
    {
        (void)!write(master, "\003", 1); /* Ctrl-C */
    }
    while (n + 1 < max && read(pipe_fd[0], &c, 1) == 1)
    {
        note[n++] = c;
    }
    note[n] = '\0';
    (void)waitpid(pid, &status, 0);
    if (sig != SIGHUP)
    {
        close(master);
    }
    close(pipe_fd[0]);
    return status;
}

static int s_bad;

static void check(const char *what, int ok, int status, const char *note)
{
    printf("%s: %s (wait status %#x, note \"%s\")\n", ok ? "PASS" : "FAIL", what, (unsigned)status,
           note);
    if (!ok)
    {
        s_bad = 1;
    }
}

int main(void)
{
    char note[16];
    int st = run(1, 0, SIGHUP, note, sizeof note);
    check("terminal closed, the host looks: it ends in order", WIFEXITED(st) && WEXITSTATUS(st) == 0 && note[0] == 'o', st, note);
    st = run(1, 0, SIGINT, note, sizeof note);
    check("Ctrl-C, the host looks: it ends in order", WIFEXITED(st) && WEXITSTATUS(st) == 0 && note[0] == 'o', st, note);
    st = run(0, 0, SIGHUP, note, sizeof note);
    check("terminal closed, the host does not look: ended by the signal, nothing run in it", WIFSIGNALED(st) && WTERMSIG(st) == SIGHUP && note[0] == '\0', st, note);
    st = run(0, 0, SIGINT, note, sizeof note);
    check("Ctrl-C, the host does not look: ended by the signal, nothing run in it", WIFSIGNALED(st) && WTERMSIG(st) == SIGINT && note[0] == '\0', st, note);
    st = run(0, 1, SIGHUP, note, sizeof note);
    check("a handler the host set before is kept", WIFEXITED(st) && WEXITSTATUS(st) == 7 && note[0] == 'h', st, note);
    return s_bad;
}
