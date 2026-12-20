/* deskhold — never-returning boot keeper for the EwokOS desk stack.
 *
 * init0.rd runs this last, in the foreground, so /etc/init.rd (the legacy X /
 * startx stack) is never executed. A long sleep() cannot be used for this:
 * EwokOS libc implements sleep(n) as usleep(n * 1000 * 1000) on a 32-bit
 * unsigned microsecond value, so big values wrap and return early (e.g.
 * 100000000 * 1e6 mod 2^32 ~= 276 s). This loop never returns.
 */
#include <unistd.h>

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    for (;;)
        usleep(100000);
    return 0;
}
