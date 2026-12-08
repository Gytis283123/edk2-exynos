/* Exact module syscall diagnostics for the A54 RAM root. No policy bypasses. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define PARAM_LIMIT 4096U
#define IMAGE_LIMIT (64U * 1024U * 1024U)

static int report(const char *call, int error)
{
    printf("MODULE_INSERT syscall=%s errno=%d result=%s\n", call, error,
           error ? "failure" : "success");
    fflush(stdout);
    return error ? 1 : 0;
}

int main(int argc, char **argv)
{
    char parameters[PARAM_LIMIT];
    size_t used = 0;
    int fd, saved, i;
    long result;
    struct stat st;
    unsigned char *image;
    size_t offset;

    /* Tiny BusyBox omits shell arithmetic; share this monotonic timer with
     * the loader's gate and insertion observer without adding an applet. */
    if ((argc == 2 && !strcmp(argv[1], "--clock")) ||
        (argc == 3 && !strcmp(argv[1], "--elapsed"))) {
        struct timespec now;
        unsigned long long start = 0, ticks;
        char *end;
        if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
            return report("clock", errno);
        ticks = (unsigned long long)now.tv_sec * 1000000000ULL +
                (unsigned long long)now.tv_nsec;
        if (argc == 3) {
            errno = 0;
            start = strtoull(argv[2], &end, 10);
            if (errno || !argv[2][0] || *end || argv[2][0] == '-' ||
                start > ticks)
                return report("clock", EINVAL);
        }
        printf("%llu\n", argc == 3 ? (ticks - start) / 1000000000ULL : ticks);
        return 0;
    }
    if (argc < 2)
        return report("arguments", EINVAL);
    parameters[0] = '\0';
    for (i = 2; i < argc; ++i) {
        size_t length = strlen(argv[i]);
        if (length + (used != 0) >= sizeof(parameters) - used)
            return report("arguments", E2BIG);
        if (used)
            parameters[used++] = ' ';
        memcpy(parameters + used, argv[i], length);
        used += length;
        parameters[used] = '\0';
    }
    fd = open(argv[1], O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return report("open", errno);

    /* Flags remain zero: kernel signatures, CRCs and policy stay enforced. */
    result = syscall(SYS_finit_module, fd, parameters, 0);
    saved = result < 0 ? errno : 0;
    report("finit_module", saved);
    if (saved != ENOSYS) {
        close(fd);
        return saved ? 1 : 0;
    }

    /* Only an unavailable syscall permits the older, equivalent interface. */
    if (fstat(fd, &st) < 0) {
        saved = errno;
        close(fd);
        return report("fstat", saved);
    }
    if (st.st_size <= 0 || (uint64_t)st.st_size > IMAGE_LIMIT) {
        close(fd);
        return report("read", st.st_size <= 0 ? ENOEXEC : EFBIG);
    }
    image = malloc((size_t)st.st_size);
    if (!image) {
        close(fd);
        return report("allocate", ENOMEM);
    }
    offset = 0;
    while (offset < (size_t)st.st_size) {
        ssize_t count = read(fd, image + offset, (size_t)st.st_size - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            saved = count < 0 ? errno : EIO;
            free(image);
            close(fd);
            return report("read", saved);
        }
        offset += (size_t)count;
    }
    close(fd);
    result = syscall(SYS_init_module, image, offset, parameters);
    saved = result < 0 ? errno : 0;
    free(image);
    return report("init_module", saved);
}
