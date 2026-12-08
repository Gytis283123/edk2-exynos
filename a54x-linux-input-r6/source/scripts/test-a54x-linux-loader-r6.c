/* Exercise the real helper's control flow with only syscall results replaced. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdarg.h>
long fixture_syscall(long number, ...);
#define syscall fixture_syscall
#define main module_insert_main
#include "../edk2-exynos/tools/linux-init/linux-module-insert.c"
#undef main
#undef syscall

static int first_error, second_error, calls;
static const char *expected_params;

long fixture_syscall(long number, ...)
{
    va_list args;
    const char *parameters;
    va_start(args, number);
    if (!calls) {
        int fd = va_arg(args, int);
        assert(number == SYS_finit_module && fd >= 0);
        parameters = va_arg(args, const char *);
        assert(va_arg(args, int) == 0);
    } else {
        const unsigned char *image = va_arg(args, const unsigned char *);
        size_t length = va_arg(args, size_t);
        assert(number == SYS_init_module && length == 17);
        assert(!memcmp(image, "invalid module!\nxx", length));
        parameters = va_arg(args, const char *);
    }
    assert(!strcmp(parameters, expected_params));
    va_end(args);
    errno = calls++ ? second_error : first_error;
    return errno ? -1 : 0;
}

int main(void)
{
    char name[] = "/tmp/a54x-module-r6-XXXXXX";
    char *args[] = {"module-insert", name, "lcd_id=00800005", "test=1", NULL};
    char *plain_args[] = {"module-insert", name, NULL};
    char large[PARAM_LIMIT + 1];
    char *large_args[] = {"module-insert", name, large, NULL};
    int fd = mkstemp(name);
    const int errors[] = {0, EPERM, EINVAL, ENOEXEC, EKEYREJECTED, ELIBBAD};
    size_t i;
    assert(fd >= 0 && write(fd, "invalid module!\nxx", 17) == 17);
    close(fd);
    first_error = 0; calls = 0; expected_params = "";
    assert(module_insert_main(2, plain_args) == 0 && calls == 1);
    memset(large, 'x', sizeof(large) - 1);
    large[sizeof(large) - 1] = '\0';
    calls = 0;
    assert(module_insert_main(3, large_args) == 1 && !calls);
    expected_params = "lcd_id=00800005 test=1";
    for (i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
        first_error = errors[i]; second_error = 0; calls = 0;
        assert(module_insert_main(4, args) == (errors[i] != 0));
        assert(calls == 1); /* Never retry a policy, ABI or format rejection. */
    }
    first_error = ENOSYS; second_error = 0; calls = 0;
    assert(module_insert_main(4, args) == 0 && calls == 2);
    first_error = ENOSYS; second_error = EKEYREJECTED; calls = 0;
    assert(module_insert_main(4, args) == 1 && calls == 2);
    fd = open(name, O_WRONLY);
    assert(fd >= 0 && ftruncate(fd, IMAGE_LIMIT + 1) == 0);
    close(fd);
    calls = 0;
    assert(module_insert_main(4, args) == 1 && calls == 1);
    unlink(name);
    calls = 0;
    assert(module_insert_main(4, args) == 1 && !calls);
    assert(module_insert_main(1, args) == 1 && !calls);
    puts("PASS helper: real control flow, flags=0, exact parameters and errno, ENOSYS-only fallback");
    return 0;
}
