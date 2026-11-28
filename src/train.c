#include "common.h"

void train_main(shm_t *sh, int m, int fifo_fd)
{
    const config_t *cfg = &sh->cfg;
    for (;;) {
        int trip = st_train_arrive(sh, m);
        if (trip < 0) break;
        announce(fifo_fd, "Train %d boarding (trip %d)", m, trip);

        int load = st_train_depart(sh, m, trip);
        if (load == 0) continue;
        announce(fifo_fd, "Train %d departed with %d passengers", m, load);
        if (cfg->verbose)
            vlog("[%9.3f ms] train %d departed, trip %d, %d/%d seats\n",
                 (now_ns() - sh->t0_ns) / 1e6, m, trip, load, cfg->capacity);

        sleep_us(cfg->travel_ms * 1000L);
        st_train_unload(sh, m, load);
        announce(fifo_fd, "Train %d: all %d passengers off", m, load);

        sleep_us(cfg->return_ms * 1000L);
    }
    sh->train_st[m].sem_ops = g_sem_ops;
}
