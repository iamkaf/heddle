/* run COMMAND ARGUMENTS: starts the command, waits, and prints its wall time
   in nanoseconds and its peak resident set in KiB. A process keeps its peak
   across exec, so a large parent's would show as the child's: this one is
   small, linked statically. */
#include <stdint.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    struct timespec a, b;
    struct rusage use;
    int status;
    if (argc < 2)
        return 2;
    clock_gettime(CLOCK_MONOTONIC, &a);
    pid_t child = fork();
    if (!child) {
        execv(argv[1], argv + 1);
        _exit(127);
    }
    if (child < 0 || wait4(child, &status, 0, &use) != child)
        return 2;
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("%lld %ld\n", (b.tv_sec - a.tv_sec) * 1000000000ll + b.tv_nsec - a.tv_nsec, use.ru_maxrss);
    return status != 0;
}
