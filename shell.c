// Quash - a tiny teaching shell
// Implements: prompt, built-ins, execvp, background (&), SIGINT handling,
// 10s timeout on foreground, redirection (<, >), and single pipe (|)

#define _GNU_SOURCE
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <limits.h>
#define MAX_COMMAND_LINE_LEN   1024
#define MAX_COMMAND_LINE_ARGS  128

// Globals
extern char **environ;
static volatile pid_t fg_child = 0;     // current foreground child PID (for timeout/ctrl-c)
static volatile sig_atomic_t alarm_fired = 0;

// -------- Utilities --------
static void trim_trailing_newline(char *s) {
    size_t n = strlen(s);
    if (n && s[n-1] == '\n') s[n-1] = '\0';
}

static void print_prompt(void) {
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) == NULL) strcpy(cwd, "?");
    printf("%s> ", cwd);
    fflush(stdout);
}

// Expand $VAR tokens in-place. Returns a malloc'd string for each token if expanded.
static char *expand_env_token(const char *tok) {
    if (tok[0] != '$') return strdup(tok);
    const char *name = tok + 1;
    if (*name == '\0') return strdup("");  // "$" alone
    const char *val = getenv(name);
    return strdup(val ? val : "");         // missing vars expand to empty
}

// Tokenize the command line into argv[]. Handles quotes ("...") and $VAR expansion.
// Returns argc. argv elements are heap-allocated and must be freed by caller.
static int tokenize(const char *line, char *argv[], int maxv) {
    int argc = 0;
    const char *p = line;
    while (*p && argc < maxv-1) {
        while (isspace((unsigned char)*p)) p++;   // skip spaces
        if (*p == '\0') break;

        // handle quotes
        char buf[MAX_COMMAND_LINE_LEN];
        int b = 0;
        if (*p == '\"' || *p == '\'') {
            char quote = *p++;
            while (*p && *p != quote && b < (int)sizeof(buf)-1) buf[b++] = *p++;
            if (*p == quote) p++;
        } else {
            while (*p && !isspace((unsigned char)*p) && b < (int)sizeof(buf)-1) buf[b++] = *p++;
        }
        buf[b] = '\0';

        // expand $VAR unless token is exactly ">" "<" "|" "&"
        if (buf[0] == '$' && strcmp(buf, ">") && strcmp(buf, "<")
            && strcmp(buf, "|") && strcmp(buf, "&"))
            argv[argc++] = expand_env_token(buf);
        else
            argv[argc++] = strdup(buf);
    }
    argv[argc] = NULL;
    return argc;
}

static void free_argv(char *argv[]) {
    for (int i = 0; argv[i]; i++) free(argv[i]);
}

// -------- Signal Handlers --------
static void sigint_shell(int sig) {
    (void)sig;
    // If a foreground child exists, send it SIGINT; otherwise just reprint prompt.
    if (fg_child > 0) {
        kill(fg_child, SIGINT);
    } else {
        write(STDOUT_FILENO, "\n", 1);
        // prompt will be printed by main loop on next iteration
    }
}

static void sigalrm_shell(int sig) {
    (void)sig;
    alarm_fired = 1;
    if (fg_child > 0) {
        // 10s timeout exceeded — terminate the foreground child
        kill(fg_child, SIGKILL);
    }
}

static void sigchld_reap(int sig) {
    (void)sig;
    // Reap any finished children (background or timed-out) to avoid zombies
    int saved = errno;
    while (waitpid(-1, NULL, WNOHANG) > 0) { }
    errno = saved;
}

// -------- Built-ins --------
static int builtin_cd(char *argv[]) {
    // cd [dir]; cd with no args -> $HOME
    const char *dest = argv[1] ? argv[1] : getenv("HOME");
    if (!dest) dest = "/";
    if (chdir(dest) != 0) perror("cd");
    return 0;
}

static int builtin_pwd(void) {
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd))) printf("%s\n", cwd);
    else perror("pwd");
    return 0;
}

static int builtin_echo(char *argv[]) {
    for (int i = 1; argv[i]; i++) {
        if (i > 1) putchar(' ');
        fputs(argv[i], stdout);
    }
    putchar('\n');
    return 0;
}

static int builtin_env(char *argv[]) {
    if (!argv[1]) { // print all
        for (char **e = environ; *e; e++) puts(*e);
        return 0;
    }
    // print specific names
    for (int i = 1; argv[i]; i++) {
        const char *v = getenv(argv[i]);
        if (v) puts(v);
    }
    return 0;
}

static int builtin_setenv(char *argv[]) {
    // Support "setenv NAME VALUE"  OR  "setenv NAME=VALUE"
    if (!argv[1]) { fprintf(stderr, "usage: setenv NAME VALUE | NAME=VALUE\n"); return 1; }

    char *name = NULL, *value = NULL;
    char *eq = strchr(argv[1], '=');
    if (eq) {
        *eq = '\0';
        name = argv[1];
        value = eq + 1;
    } else {
        if (!argv[2]) { fprintf(stderr, "usage: setenv NAME VALUE\n"); return 1; }
        name = argv[1];
        value = argv[2];
    }
    if (setenv(name, value, 1) != 0) perror("setenv");
    return 0;
}

static bool is_builtin(const char *cmd) {
    return cmd &&
           (!strcmp(cmd, "cd") || !strcmp(cmd, "pwd") || !strcmp(cmd, "echo") ||
            !strcmp(cmd, "env") || !strcmp(cmd, "setenv") || !strcmp(cmd, "exit"));
}

static int run_builtin(char *argv[]) {
    if (!argv[0]) return 0;
    if (!strcmp(argv[0], "cd")) return builtin_cd(argv);
    if (!strcmp(argv[0], "pwd")) return builtin_pwd();
    if (!strcmp(argv[0], "echo")) return builtin_echo(argv);
    if (!strcmp(argv[0], "env"))  return builtin_env(argv);
    if (!strcmp(argv[0], "setenv")) return builtin_setenv(argv);
    if (!strcmp(argv[0], "exit")) exit(0);
    return 1;
}

// -------- Exec Helpers (redirection / piping) --------
struct io_spec { char *infile; char *outfile; };

static void parse_redirection(char *argv[], struct io_spec *io, bool *bg, int *pipepos) {
    io->infile = io->outfile = NULL;
    *bg = false;
    *pipepos = -1;

    // Scan argv and remove tokens for <, >, &, |
    int w = 0;
    for (int r = 0; argv[r]; r++) {
        if (!strcmp(argv[r], "<") && argv[r+1]) {
            io->infile = argv[r+1]; r++; continue;
        }
        if (!strcmp(argv[r], ">") && argv[r+1]) {
            io->outfile = argv[r+1]; r++; continue;
        }
        if (!strcmp(argv[r], "&")) {
            *bg = true; continue;
        }
        if (!strcmp(argv[r], "|")) {
            *pipepos = w; // position where first cmd ends
            argv[w++] = NULL; // will mark split
            continue;
        }
        argv[w++] = argv[r];
    }
    argv[w] = NULL;
}

static void apply_redirection(const struct io_spec *io) {
    if (io->infile) {
        int fd = open(io->infile, O_RDONLY);
        if (fd < 0) { perror("open <"); exit(1); }
        if (dup2(fd, STDIN_FILENO) < 0) { perror("dup2 <"); exit(1); }
        close(fd);
    }
    if (io->outfile) {
        int fd = open(io->outfile, O_WRONLY|O_CREAT|O_TRUNC, 0666);
        if (fd < 0) { perror("open >"); exit(1); }
        if (dup2(fd, STDOUT_FILENO) < 0) { perror("dup2 >"); exit(1); }
        close(fd);
    }
}

// -------- Run external command(s) --------
static void run_external(char *argv[]) {
    if (!argv[0]) return;

    struct io_spec io;
    bool background = false;
    int pipepos;
    parse_redirection(argv, &io, &background, &pipepos);

    // Single pipeline support: cmd1 | cmd2
    if (pipepos >= 0) {
        int fds[2];
        if (pipe(fds) < 0) { perror("pipe"); return; }

        pid_t c1 = fork();
        if (c1 == 0) {
            // child 1: writer
            signal(SIGINT, SIG_DFL);
            dup2(fds[1], STDOUT_FILENO);
            close(fds[0]); close(fds[1]);
            apply_redirection(&io); // allow redirection on first half if desired
            execvp(argv[0], argv);
            perror("execvp");
            exit(127);
        }
        pid_t c2 = fork();
        if (c2 == 0) {
            // child 2: reader
            signal(SIGINT, SIG_DFL);
            dup2(fds[0], STDIN_FILENO);
            close(fds[0]); close(fds[1]);
            // second command starts at &argv[pipepos+1]
            execvp(&argv[pipepos+1][0], &argv[pipepos+1]);
            perror("execvp");
            exit(127);
        }
        close(fds[0]); close(fds[1]);

        if (background) {
            // background pipeline: don't wait
            return;
        }
        // Foreground: wait for both with a 10s timeout
        fg_child = c2;                       // point timeout/ctrl-c at “last” process
        alarm_fired = 0;
        alarm(10);
        int status;
        waitpid(c1, NULL, 0);                // wait left
        waitpid(c2, &status, 0);             // wait right (fg)
        alarm(0);
        fg_child = 0;
        if (alarm_fired) printf("[timeout] killed process group\n");
        return;
    }

    // No pipe: single command
    pid_t pid = fork();
    if (pid == 0) {
        // child: restore default SIGINT; do redirection; exec
        signal(SIGINT, SIG_DFL);
        apply_redirection(&io);
        execvp(argv[0], argv);
        perror("execvp");
        exit(127);
    }
    if (pid < 0) { perror("fork"); return; }

    if (background) {
        // Don't wait
        return;
    }

    // Foreground with 10s timeout
    fg_child = pid;
    alarm_fired = 0;
    alarm(10);

    int status;
    if (waitpid(pid, &status, 0) < 0) perror("waitpid");

    alarm(0);
    fg_child = 0;
    if (alarm_fired) printf("[timeout] process exceeded 10s and was terminated\n");
}

// -------- Main loop --------
int main(void) {
    // Install shell handlers
    struct sigaction sa_int  = {.sa_handler = sigint_shell};
    struct sigaction sa_alrm = {.sa_handler = sigalrm_shell};
    struct sigaction sa_chld = {.sa_handler = sigchld_reap, .sa_flags = SA_RESTART};
    sigemptyset(&sa_int.sa_mask);  sigaction(SIGINT,  &sa_int,  NULL);
    sigemptyset(&sa_alrm.sa_mask); sigaction(SIGALRM, &sa_alrm, NULL);
    sigemptyset(&sa_chld.sa_mask); sigaction(SIGCHLD, &sa_chld, NULL);
    // Ignore SIGTSTP in shell (Ctrl-Z)
    signal(SIGTSTP, SIG_IGN);

    char line[MAX_COMMAND_LINE_LEN];

    for (;;) {
        print_prompt();

        if (!fgets(line, sizeof(line), stdin)) {
            // EOF (Ctrl-D)
            putchar('\n');
            break;
        }
        trim_trailing_newline(line);
        if (line[0] == '\0') continue;

        // Tokenize
        char *argv[MAX_COMMAND_LINE_ARGS] = {0};
        int argc = tokenize(line, argv, MAX_COMMAND_LINE_ARGS);
        if (argc == 0) { free_argv(argv); continue; }

        // Built-ins
        if (is_builtin(argv[0])) {
            run_builtin(argv);
            free_argv(argv);
            continue;
        }

        // External
        run_external(argv);
        free_argv(argv);
    }
    return 0;
}
