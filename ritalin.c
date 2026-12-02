#include <CoreGraphics/CoreGraphics.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_INTERVAL_SEC 240
#define WORKER_FLAG "--worker"

// Posted at the current position on purpose: it counts as input, but the cursor stays put
// and apps that react to mouse movement (video players, for example) are left alone.
static void postMouseEvent(void) {
    CGEventRef probe = CGEventCreate(NULL);
    if (!probe) return;
    CGPoint pt = CGEventGetLocation(probe);
    CFRelease(probe);

    CGEventRef move = CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
    if (move) {
        CGEventPost(kCGHIDEventTap, move);
        CFRelease(move);
    }
}

static const char *pidFilePath(void) {
    static char path[PATH_MAX];
    const char *home = getenv("HOME");
    snprintf(path, sizeof path, "%s/.ritalin.pid", home ? home : "/tmp");
    return path;
}

static pid_t runningPid(void) {
    int fd = open(pidFilePath(), O_RDONLY);
    if (fd < 0) return 0;

    pid_t pid = 0;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        char buf[32] = {0};
        if (read(fd, buf, sizeof buf - 1) > 0) pid = (pid_t)atol(buf);
    }
    close(fd);
    return pid;
}

static int processExists(pid_t pid) {
    return kill(pid, 0) == 0 || errno == EPERM;
}

static long parseMinutes(const char *s) {
    char *end;
    long n = strtol(s, &end, 10);
    if (end == s || n <= 0) return 0;
    if (*end == '\0' || strcmp(end, "m") == 0) return n <= INT_MAX ? n : 0;
    if (strcmp(end, "h") == 0) return n <= INT_MAX / 60 ? n * 60 : 0;
    return 0;
}

static long parseInterval(const char *s) {
    char *end;
    long n = strtol(s, &end, 10);
    if (end == s || n <= 0) return 0;
    if (strcmp(end, "s") == 0) return n <= INT_MAX ? n : 0;
    if (strcmp(end, "m") == 0) return n <= INT_MAX / 60 ? n * 60 : 0;
    return 0;
}

static pid_t parsePid(const char *s) {
    char *end;
    long n = strtol(s, &end, 10);
    if (end == s || *end != '\0' || n <= 0 || n > INT_MAX) return 0;
    return (pid_t)n;
}

static const char *describeDuration(long seconds) {
    static char text[32];
    long n = seconds;
    const char *unit = "second";
    if (seconds % 3600 == 0) {
        n = seconds / 3600;
        unit = "hour";
    } else if (seconds % 60 == 0) {
        n = seconds / 60;
        unit = "minute";
    }
    snprintf(text, sizeof text, "%ld %s%s", n, unit, n == 1 ? "" : "s");
    return text;
}

static int runWorker(long minutes, long interval, pid_t watched) {
    time_t deadline = minutes > 0 ? time(NULL) + (time_t)minutes * 60 : 0;
    if (interval <= 0 || interval > INT_MAX) interval = DEFAULT_INTERVAL_SEC;

    chdir("/");

    for (;;) {
        postMouseEvent();
        time_t next = time(NULL) + interval;

        for (;;) {
            time_t now = time(NULL);
            if (deadline && now >= deadline) return 0;
            if (watched > 0 && !processExists(watched)) return 0;
            if (now >= next) break;

            time_t nap = next - now;
            if (deadline && deadline - now < nap) nap = deadline - now;
            if (watched > 0 && nap > 1) nap = 1;
            sleep((unsigned int)nap);
        }
    }
}

// Returns the pid of the forked child, or -1. With orphan set, that child is only a short-lived
// intermediate that the caller must reap; the worker itself then belongs to no one.
static pid_t spawnWorker(long minutes, long interval, pid_t watched, int orphan) {
    char exe[PATH_MAX];
    uint32_t exeSize = sizeof exe;
    if (_NSGetExecutablePath(exe, &exeSize) != 0) {
        fprintf(stderr, "ritalin: path to executable is too long\n");
        return -1;
    }
    char minutesArg[32];
    char intervalArg[32];
    char watchedArg[32];
    snprintf(minutesArg, sizeof minutesArg, "%ld", minutes);
    snprintf(intervalArg, sizeof intervalArg, "%ld", interval);
    snprintf(watchedArg, sizeof watchedArg, "%d", (int)watched);

    pid_t pid = fork();
    if (pid < 0) perror("ritalin: fork");
    if (pid != 0) return pid;

    // Re-exec instead of calling runWorker() here: CoreGraphics is not safe after fork without exec.
    // An open pid-file descriptor is inherited on purpose: that is what keeps the pid file locked.
    setsid();
    if (orphan) {
        pid_t worker = fork();
        if (worker != 0) _exit(worker > 0 ? 0 : 1);
    }
    int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }
    execl(exe, exe, WORKER_FLAG, minutesArg, intervalArg, watchedArg, (char *)NULL);
    _exit(127);
}

static int cmdStart(long minutes, long interval, pid_t watched) {
    int fd = open(pidFilePath(), O_RDWR | O_CREAT, 0600);
    if (fd < 0) {
        perror(pidFilePath());
        return 1;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        fprintf(stderr, "ritalin is already running. Stop it first with \"ritalin stop\".\n");
        return 1;
    }
    if (ftruncate(fd, 0) != 0) {
        perror("ritalin: ftruncate");
        return 1;
    }

    pid_t pid = spawnWorker(minutes, interval, watched, 0);
    if (pid < 0) return 1;

    dprintf(fd, "%d\n", (int)pid);

    printf("ritalin started (pid %d), sending a mouse event every %s. ", (int)pid, describeDuration(interval));
    if (minutes > 0 && watched > 0) {
        printf("Stops by itself after %s or when process %d exits, whichever comes first",
               describeDuration(minutes * 60), (int)watched);
    } else if (minutes > 0) {
        printf("Stops by itself in %s", describeDuration(minutes * 60));
    } else if (watched > 0) {
        printf("Stops by itself when process %d exits", (int)watched);
    }
    if (minutes > 0 || watched > 0) {
        printf(", or with \"ritalin stop\".\n");
    } else {
        printf("Stop it with \"ritalin stop\".\n");
    }
    return 0;
}

// The worker watches this process, which then turns into the command. Nothing of ritalin stays
// between the terminal and the command, and the command gets no unexpected child process.
static int cmdRun(char **command, long interval) {
    pid_t helper = spawnWorker(0, interval, getpid(), 1);
    int status = 0;
    if (helper < 0 || waitpid(helper, &status, 0) != helper || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "ritalin: could not start the background worker\n");
        return 1;
    }

    execvp(command[0], command);
    int execError = errno;
    fprintf(stderr, "ritalin: %s: %s\n", command[0], strerror(execError));
    return execError == ENOENT ? 127 : 126;
}

static int cmdStop(void) {
    pid_t pid = runningPid();
    if (pid <= 0) {
        printf("ritalin is not running.\n");
        return 0;
    }
    if (kill(pid, SIGTERM) != 0) {
        perror("ritalin: kill");
        return 1;
    }
    for (int i = 0; i < 50; i++) {
        if (runningPid() == 0) {
            printf("ritalin stopped.\n");
            return 0;
        }
        usleep(100000);
    }
    fprintf(stderr, "ritalin: pid %d did not exit\n", (int)pid);
    return 1;
}

static int cmdStatus(void) {
    pid_t pid = runningPid();
    if (pid > 0) {
        printf("ritalin is running (pid %d).\n", (int)pid);
        return 0;
    }
    printf("ritalin is not running.\n");
    return 1;
}

static void usage(void) {
    fprintf(stderr,
            "usage: ritalin [time N] [wait PID] [every T]   start in the background\n"
            "       ritalin [every T] run COMMAND [ARGS]    stay active while COMMAND runs\n"
            "       ritalin stop                            stop the background instance\n"
            "       ritalin status                          show whether it is running\n"
            "\n"
            "  time N     stop automatically after N minutes; add h for hours, e.g. 8h\n"
            "  wait PID   stop automatically when the process with that id exits\n"
            "  every T    time between mouse events, e.g. 30s or 5m (default 4m)\n");
}

int main(int argc, char **argv) {
    if (argc == 5 && strcmp(argv[1], WORKER_FLAG) == 0) {
        return runWorker(atol(argv[2]), atol(argv[3]), (pid_t)atol(argv[4]));
    }

    if (argc == 2 && strcmp(argv[1], "stop") == 0) return cmdStop();
    if (argc == 2 && strcmp(argv[1], "status") == 0) return cmdStatus();

    long minutes = 0;
    long interval = DEFAULT_INTERVAL_SEC;
    pid_t watched = 0;
    char **command = NULL;

    for (int i = 1; i < argc; i += 2) {
        const char *value = i + 1 < argc ? argv[i + 1] : NULL;

        if (value && strcmp(argv[i], "run") == 0) {
            command = &argv[i + 1];
            break;
        } else if (value && strcmp(argv[i], "time") == 0) {
            minutes = parseMinutes(value);
            if (minutes <= 0) {
                fprintf(stderr, "ritalin: \"%s\" is not a valid duration, use minutes or something like 90m or 8h\n", value);
                return 2;
            }
        } else if (value && strcmp(argv[i], "every") == 0) {
            interval = parseInterval(value);
            if (interval <= 0) {
                fprintf(stderr, "ritalin: \"%s\" is not a valid interval, use something like 30s or 5m\n", value);
                return 2;
            }
        } else if (value && strcmp(argv[i], "wait") == 0) {
            watched = parsePid(value);
            if (watched <= 0) {
                fprintf(stderr, "ritalin: \"%s\" is not a valid process id\n", value);
                return 2;
            }
            if (!processExists(watched)) {
                fprintf(stderr, "ritalin: there is no process with id %d\n", (int)watched);
                return 1;
            }
        } else {
            usage();
            return 2;
        }
    }

    if (command) {
        if (minutes > 0 || watched > 0) {
            fprintf(stderr, "ritalin: \"run\" cannot be combined with \"time\" or \"wait\"\n");
            return 2;
        }
        return cmdRun(command, interval);
    }

    return cmdStart(minutes, interval, watched);
}
