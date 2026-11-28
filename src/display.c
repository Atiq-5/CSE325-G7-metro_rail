#include "common.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void display_main(shm_t *sh, const char *fifo_name)
{
    int fd = open(fifo_name, O_RDONLY);
    if (fd == -1) die("open fifo (display)");
    FILE *in = fdopen(fd, "r");
    if (in == NULL) die("fdopen");

    char line[PIPE_BUF];
    long n = 0;
    while (fgets(line, sizeof line, in) != NULL) {
        n++;
        line[strcspn(line, "\n")] = '\0';
        if (sh->cfg.verbose)
            vlog("[%9.3f ms] DISPLAY | %s\n",
                 (now_ns() - sh->t0_ns) / 1e6, line);
    }
    fclose(in);
    sh->announcements = n;
}
