#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

long g_sem_ops = 0;
volatile sig_atomic_t g_stop = 0;
void (*g_on_stop)(void) = NULL;

void die(const char *what)
{
    perror(what);
    if (g_on_stop) g_on_stop();
    _exit(1);
}

void sem_P(sem_t *s)
{
    for (;;) {
        if (g_stop && g_on_stop) g_on_stop();
        int r;
        if (g_on_stop) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 200000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
            r = sem_timedwait(s, &ts);
        } else {
            r = sem_wait(s);
        }
        if (r == 0) break;
        if (errno != EINTR && errno != ETIMEDOUT) die("sem_wait");
    }
    g_sem_ops++;
}

int sem_P_until(sem_t *s, const struct timespec *abs_realtime)
{
    for (;;) {
        if (sem_timedwait(s, abs_realtime) == 0) {
            g_sem_ops++;
            return 1;
        }
        if (errno == ETIMEDOUT) return 0;
        if (errno != EINTR) die("sem_timedwait");
    }
}

void sem_V(sem_t *s)
{
    if (sem_post(s) == -1) die("sem_post");
    g_sem_ops++;
}

shm_t *ipc_create(const config_t *cfg, char *shm_name, char *fifo_name,
                  size_t namelen, size_t *size_out)
{
    size_t size = sizeof(shm_t) + (size_t)cfg->passengers * sizeof(pass_rec_t);
    snprintf(shm_name, namelen, "%s%d", SHM_PREFIX, (int)getpid());
    snprintf(fifo_name, namelen, "%s%d", FIFO_PREFIX, (int)getpid());

    int fd = shm_open(shm_name, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd == -1) die("shm_open");
    if (ftruncate(fd, (off_t)size) == -1) { shm_unlink(shm_name); die("ftruncate"); }
    shm_t *sh = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (sh == MAP_FAILED) { shm_unlink(shm_name); die("mmap"); }
    close(fd);

    memset(sh, 0, sizeof(shm_t));
    sh->cfg = *cfg;
    sh->boarding_train = NO_TRAIN;
    sh->cur_trip = -1;
    for (int p = 0; p < cfg->passengers; p++) {
        sh->pass[p].trip = -1;
        sh->pass[p].train = NO_TRAIN;
    }

    if (sem_init(&sh->mutex, 1, 1) == -1) die("sem_init(mutex)");
    for (int c = 0; c < NCLASS; c++)
        if (sem_init(&sh->board_q[c], 1, 0) == -1) die("sem_init(board_q)");
    if (sem_init(&sh->all_aboard, 1, 0) == -1) die("sem_init(all_aboard)");
    for (int m = 0; m < MAX_TRAINS; m++) {
        if (sem_init(&sh->unload[m], 1, 0) == -1)  die("sem_init(unload)");
        if (sem_init(&sh->all_off[m], 1, 0) == -1) die("sem_init(all_off)");
        if (sem_init(&sh->turn_s[m], 1, m == 0 ? 1 : 0) == -1) die("sem_init(turn)");
    }

    mon_init(&sh->mon);
    for (int c = 0; c < NCLASS; c++) cond_init(&sh->c_board[c]);
    cond_init(&sh->c_full);
    for (int m = 0; m < MAX_TRAINS; m++) {
        cond_init(&sh->c_turn[m]);
        cond_init(&sh->c_unload[m]);
        cond_init(&sh->c_all_off[m]);
    }

    unlink(fifo_name);
    if (mkfifo(fifo_name, 0600) == -1) { shm_unlink(shm_name); die("mkfifo"); }

    *size_out = size;
    return sh;
}

void ipc_destroy(shm_t *sh, const char *shm_name, const char *fifo_name,
                 size_t size)
{
    if (sh != NULL) {
        sem_destroy(&sh->mutex);
        for (int c = 0; c < NCLASS; c++) {
            sem_destroy(&sh->board_q[c]);
            cond_destroy(&sh->c_board[c]);
        }
        sem_destroy(&sh->all_aboard);
        cond_destroy(&sh->c_full);
        for (int m = 0; m < MAX_TRAINS; m++) {
            sem_destroy(&sh->unload[m]);
            sem_destroy(&sh->all_off[m]);
            sem_destroy(&sh->turn_s[m]);
            cond_destroy(&sh->c_turn[m]);
            cond_destroy(&sh->c_unload[m]);
            cond_destroy(&sh->c_all_off[m]);
        }
        mon_destroy(&sh->mon);
        munmap(sh, size);
    }
    shm_unlink(shm_name);
    unlink(fifo_name);
}

int ipc_gone(const char *shm_name, const char *fifo_name)
{
    int fd = shm_open(shm_name, O_RDONLY, 0);
    if (fd != -1) { close(fd); return 0; }
    struct stat st;
    if (stat(fifo_name, &st) == 0) return 0;
    return 1;
}
