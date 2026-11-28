#include "common.h"

#include <errno.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

void passenger_main(shm_t *sh, int p, int cls)
{
    pass_rec_t *r = &sh->pass[p];
    r->cls = cls;
    r->arrive_ns = now_ns();

    int train = st_board(sh, p, cls);
    if (train >= 0) {
        if (sh->cfg.verbose)
            vlog("[%9.3f ms] passenger %3d (%s) boarded train %d, waited "
                 "%.3f ms\n", (r->board_ns - sh->t0_ns) / 1e6, p,
                 cls == PRIO ? "prio" : "norm", train,
                 (r->board_ns - r->arrive_ns) / 1e6);
        st_alight(sh, p, train);
    }
    r->sem_ops = g_sem_ops;
}

static void reap(int blocking)
{
    while (waitpid(-1, NULL, blocking ? 0 : WNOHANG) > 0)
        ;
}

void generator_main(shm_t *sh)
{
    const config_t *cfg = &sh->cfg;
    unsigned rs = cfg->seed * 1000003u + 17u;
    long long deadline = 0;
    if (cfg->seconds > 0)
        deadline = sh->t0_ns + (long long)(cfg->seconds * 1e9);

    for (int p = 0; p < cfg->passengers; p++) {
        if (deadline && now_ns() >= deadline) break;
        if (cfg->gap_ms > 0)
            sleep_us((long)(rand_r(&rs) % (unsigned)(cfg->gap_ms * 1000 + 1)));
        int cls = (int)(rand_r(&rs) % 100u) < cfg->prio_pct ? PRIO : NORM;

        st_created(sh);
        pid_t pid = fork();
        if (pid == -1) die("fork passenger");
        if (pid == 0) {
            g_sem_ops = 0;
            passenger_main(sh, p, cls);
            _exit(0);
        }
        reap(0);
    }
    sh->gen_done_ns = now_ns();
    st_gen_finished(sh);
    reap(1);
    sh->gen_st.sem_ops = g_sem_ops;
}
