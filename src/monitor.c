#include "common.h"

#include <errno.h>
#include <time.h>

void mon_init(monitor_t *m)
{
    if (sem_init(&m->mutex, 1, 1) == -1) die("sem_init(mon.mutex)");
    if (sem_init(&m->next, 1, 0) == -1)  die("sem_init(mon.next)");
    m->next_count = 0;
}

void mon_destroy(monitor_t *m)
{
    sem_destroy(&m->mutex);
    sem_destroy(&m->next);
}

void mon_enter(monitor_t *m)
{
    sem_P(&m->mutex);
}

void mon_leave(monitor_t *m)
{
    if (m->next_count > 0)
        sem_V(&m->next);
    else
        sem_V(&m->mutex);
}

void cond_init(cond_t *c)
{
    if (sem_init(&c->sem, 1, 0) == -1)  die("sem_init(cond)");
    if (sem_init(&c->lock, 1, 1) == -1) die("sem_init(cond.lock)");
    c->count = 0;
}

void cond_destroy(cond_t *c)
{
    sem_destroy(&c->sem);
    sem_destroy(&c->lock);
}

static void release_monitor(monitor_t *m)
{
    if (m->next_count > 0)
        sem_V(&m->next);
    else
        sem_V(&m->mutex);
}

void cond_wait(monitor_t *m, cond_t *c)
{
    sem_P(&c->lock);
    c->count++;
    sem_V(&c->lock);
    release_monitor(m);
    sem_P(&c->sem);
}

void cond_signal(monitor_t *m, cond_t *c)
{
    sem_P(&c->lock);
    if (c->count > 0) {
        c->count--;
        m->next_count++;
        sem_V(&c->sem);
        sem_V(&c->lock);
        sem_P(&m->next);
        m->next_count--;
    } else {
        sem_V(&c->lock);
    }
}

int cond_timedwait(monitor_t *m, cond_t *c, double ms)
{
    sem_P(&c->lock);
    c->count++;
    sem_V(&c->lock);
    release_monitor(m);

    struct timespec dl;
    clock_gettime(CLOCK_REALTIME, &dl);
    long long ns = dl.tv_nsec + (long long)(ms * 1e6);
    dl.tv_sec += (time_t)(ns / 1000000000LL);
    dl.tv_nsec = (long)(ns % 1000000000LL);

    for (;;) {
        if (sem_timedwait(&c->sem, &dl) == 0) {
            g_sem_ops++;
            return 1;
        }
        if (errno == ETIMEDOUT) break;
        if (errno != EINTR) die("sem_timedwait");
    }

    sem_P(&c->lock);
    if (sem_trywait(&c->sem) == 0) {
        g_sem_ops++;
        sem_V(&c->lock);
        return 1;
    }
    c->count--;
    sem_V(&c->lock);
    sem_P(&m->mutex);
    return 0;
}
