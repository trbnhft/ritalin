#include <CoreGraphics/CoreGraphics.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_INTERVAL_SEC 240
#define WORKER_FLAG "--worker"

static void jiggleOnePx(void) {
    CGEventRef probe = CGEventCreate(NULL);
    if (!probe) return;
    CGPoint pt = CGEventGetLocation(probe);
    CFRelease(probe);

    CGPoint nudged = CGPointMake(pt.x + 1.0, pt.y);

    CGEventRef move1 = CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, nudged, kCGMouseButtonLeft);
    if (move1) {
        CGEventPost(kCGHIDEventTap, move1);
        CFRelease(move1);
    }

    usleep(50000); // 50 ms

    CGEventRef move2 = CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
    if (move2) {
        CGEventPost(kCGHIDEventTap, move2);
        CFRelease(move2);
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

static long parseMinutes(const char *s) {
    char *end;
    long n = strtol(s, &end, 10);
    if (end == s || *end != '\0' || n <= 0 || n > LONG_MAX / 60) return 0;
    return n;
}

static long parseInterval(const char *s) {
    char *end;
    long n = strtol(s, &end, 10);
    if (end == s || n <= 0) return 0;
    if (strcmp(end, "s") == 0) return n <= INT_MAX ? n : 0;
    if (strcmp(end, "m") == 0) return n <= INT_MAX / 60 ? n * 60 : 0;
    return 0;
}

static const char *describeInterval(long seconds) {
    static char text[32];
    int wholeMinutes = seconds % 60 == 0;
    long n = wholeMinutes ? seconds / 60 : seconds;
    snprintf(text, sizeof text, "%ld %s%s", n, wholeMinutes ? "minute" : "second", n == 1 ? "" : "s");
    return text;
}

static int runWorker(long minutes, long interval) {
    time_t deadline = minutes > 0 ? time(NULL) + (time_t)minutes * 60 : 0;
    if (interval <= 0 || interval > INT_MAX) interval = DEFAULT_INTERVAL_SEC;

    chdir("/");

    for (;;) {
        jiggleOnePx();

        if (deadline) {
            time_t left = deadline - time(NULL);
            if (left <= interval) {
                if (left > 0) sleep((unsigned int)left);
                return 0;
            }
        }
        sleep((unsigned int)interval);
    }
}

static int cmdStart(long minutes, long interval) {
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

    char exe[PATH_MAX];
    uint32_t exeSize = sizeof exe;
    if (_NSGetExecutablePath(exe, &exeSize) != 0) {
        fprintf(stderr, "ritalin: path to executable is too long\n");
        return 1;
    }
    char minutesArg[32];
    char intervalArg[32];
    snprintf(minutesArg, sizeof minutesArg, "%ld", minutes);
    snprintf(intervalArg, sizeof intervalArg, "%ld", interval);

    pid_t pid = fork();
    if (pid < 0) {
        perror("ritalin: fork");
        return 1;
    }

    if (pid == 0) {
        // Re-exec instead of calling runWorker() here: CoreGraphics is not safe after fork without exec.
        // fd is left open on purpose: the worker inherits it, and that keeps the pid file locked.
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) close(devnull);
        }
        execl(exe, exe, WORKER_FLAG, minutesArg, intervalArg, (char *)NULL);
        _exit(127);
    }

    dprintf(fd, "%d\n", (int)pid);

    printf("ritalin started (pid %d), jiggling every %s. ", (int)pid, describeInterval(interval));
    if (minutes > 0) {
        printf("Stops by itself in %ld minute%s, or with \"ritalin stop\".\n", minutes, minutes == 1 ? "" : "s");
    } else {
        printf("Stop it with \"ritalin stop\".\n");
    }
    return 0;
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
            "usage: ritalin [time N] [every T]   start in the background\n"
            "       ritalin stop                 stop the background instance\n"
            "       ritalin status               show whether it is running\n"
            "\n"
            "  time N     stop automatically after N minutes\n"
            "  every T    time between jiggles, e.g. 30s or 5m (default 4m)\n");
}

int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], WORKER_FLAG) == 0) return runWorker(atol(argv[2]), atol(argv[3]));

    if (argc == 2 && strcmp(argv[1], "stop") == 0) return cmdStop();
    if (argc == 2 && strcmp(argv[1], "status") == 0) return cmdStatus();

    long minutes = 0;
    long interval = DEFAULT_INTERVAL_SEC;

    for (int i = 1; i < argc; i += 2) {
        const char *value = i + 1 < argc ? argv[i + 1] : NULL;

        if (value && strcmp(argv[i], "time") == 0) {
            minutes = parseMinutes(value);
            if (minutes <= 0) {
                fprintf(stderr, "ritalin: \"%s\" is not a valid number of minutes\n", value);
                return 2;
            }
        } else if (value && strcmp(argv[i], "every") == 0) {
            interval = parseInterval(value);
            if (interval <= 0) {
                fprintf(stderr, "ritalin: \"%s\" is not a valid interval, use something like 30s or 5m\n", value);
                return 2;
            }
        } else {
            usage();
            return 2;
        }
    }

    return cmdStart(minutes, interval);
}
