/*
 * moxi_dump - print the whole logical content of a moxi file as JSON.
 *
 * The same as `moxi dump`, as a small program of its own for
 * tools/crosscheck.sh. The printing is in cli/dump.c.
 *
 * usage: moxi_dump FILE
 */
#include "cli/dump.c"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char **argv)
{
    moxi_open_options oo;
    moxi_file *file = NULL;
    char err[256] = "";
    int rc, bad;

    if (argc != 2) {
        fprintf(stderr, "usage: moxi_dump FILE\n");
        return 2;
    }
#if defined(_WIN32)
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    memset(&oo, 0, sizeof oo);
    oo.errbuf = err;
    oo.errbuf_size = sizeof err;
    rc = moxi_open_path(argv[1], &oo, &file);
    if (rc != MOXI_OK) {
        fprintf(stderr, "moxi_dump: %s: %s\n", moxi_strerror(rc), err);
        return 1;
    }
    if ((rc = moxi_validate(file)) != MOXI_OK) {
        fprintf(stderr, "moxi_dump: %s: %s\n", moxi_strerror(rc), moxi_errmsg(file));
        moxi_close(file);
        return 1;
    }
    bad = cli_dump(file);
    moxi_close(file);
    return bad;
}
