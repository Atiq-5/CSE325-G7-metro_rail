#include "common.h"

#include <sched.h>
#include <time.h>

static int seat_for(const shm_t *sh, int cls)
{
    int K = sh->cfg.capacity, P = sh->cfg.reserved;
    if (!sh->doors_open || sh->load >= K) return SEAT_NONE;
    int res_free  = sh->res_taken < P;
    int norm_free = (sh->load - sh->res_taken) < (K - P);
    if (cls == PRIO)
        return res_free ? SEAT_RESERVED : norm_free ? SEAT_NORMAL : SEAT_NONE;
    if (norm_free) return SEAT_NORMAL;
    if (res_free && sh->waiting[PRIO] == 0) return SEAT_RESERVED;
    return SEAT_NONE;
}

static void take_seat(shm_t *sh, int seat, int cls)
{
    if (cls == NORM && seat == SEAT_RESERVED && sh->waiting[PRIO] > 0)
        sh->reserved_viol++;
    sh->load++;
    if (seat == SEAT_RESERVED) sh->res_taken++;
    sh->seated_total++;
    sh->onboard[sh->boarding_train]++;
    sh->trips[sh->cur_trip].load = sh->load;
}

static int ending(const shm_t *sh)
{
    return sh->gen_done && sh->seated_total == sh->created;
}

static void record_boarding(shm_t *sh, int p, int trip, int train, int seat,
                            long long t)
{
    pass_rec_t *r = &sh->pass[p];
    r->trip = trip;
    r->train = train;
    r->seat = seat;
    r->board_ns = t;
    r->rides++;
}

static int open_trip(shm_t *sh, int m)
{
    int trip = sh->ntrips++;
    sh->trips[trip].train = m;
    sh->trips[trip].open_ns = now_ns();
    sh->cur_trip = trip;
    sh->boarding_train = m;
    sh->load = 0;
    sh->res_taken = 0;
    sh->go_signalled = 0;
    sh->want_any = 0;
    sh->doors_open = 1;
    return trip;
}

static int close_trip(shm_t *sh, int trip)
{
    sh->doors_open = 0;
    sh->boarding_train = NO_TRAIN;
    sh->trips[trip].close_ns = now_ns();
    sh->trips[trip].departed = sh->load > 0;
    return sh->load;
}

/* ==== BEGIN SEM ==== */

static void sem_check_go(shm_t *sh)
{
    if (sh->doors_open && !sh->go_signalled &&
        (sh->load == sh->cfg.capacity || ending(sh) ||
         (sh->want_any && sh->load > 0))) {
        sh->go_signalled = 1;
        sem_V(&sh->all_aboard);
    }
}

static void sem_grant(shm_t *sh)
{
    for (;;) {
        int cls, seat;
        if (sh->waiting[PRIO] > 0 && (seat = seat_for(sh, PRIO))) cls = PRIO;
        else if (sh->waiting[NORM] > 0 && (seat = seat_for(sh, NORM))) cls = NORM;
        else break;
        sh->waiting[cls]--;
        take_seat(sh, seat, cls);
        ticket_q_t *q = &sh->tickets[cls];
        int i = (q->head + q->count) % MAX_PASSENGERS;
        q->t[i] = (ticket_t){ sh->cur_trip, sh->boarding_train, seat, now_ns() };
        q->count++;
        sem_V(&sh->board_q[cls]);
    }
}

static int sem_board(shm_t *sh, int p, int cls)
{
    sem_P(&sh->mutex);
    int seat = sh->waiting[cls] == 0 ? seat_for(sh, cls) : SEAT_NONE;
    if (seat != SEAT_NONE) {
        take_seat(sh, seat, cls);
        record_boarding(sh, p, sh->cur_trip, sh->boarding_train, seat, now_ns());
        int train = sh->boarding_train;
        sem_check_go(sh);
        sem_V(&sh->mutex);
        return train;
    }
    sh->waiting[cls]++;
    sem_V(&sh->mutex);
    sem_P(&sh->board_q[cls]);
    sem_P(&sh->mutex);
    ticket_q_t *q = &sh->tickets[cls];
    ticket_t t = q->t[q->head];
    q->head = (q->head + 1) % MAX_PASSENGERS;
    q->count--;
    record_boarding(sh, p, t.trip, t.train, t.seat, t.t_ns);
    sem_V(&sh->mutex);
    return t.train;
}

static void sem_alight(shm_t *sh, int p, int train)
{
    sem_P(&sh->unload[train]);
    sem_P(&sh->mutex);
    sh->pass[p].alight_ns = now_ns();
    int last = --sh->onboard[train] == 0;
    sem_V(&sh->mutex);
    if (last) sem_V(&sh->all_off[train]);
}

static int sem_train_arrive(shm_t *sh, int m)
{
    sem_P(&sh->turn_s[m]);
    sem_P(&sh->mutex);
    if (ending(sh)) {
        sem_V(&sh->mutex);
        sem_V(&sh->turn_s[(m + 1) % sh->cfg.trains]);
        return -1;
    }
    int trip = open_trip(sh, m);
    sem_grant(sh);
    sem_check_go(sh);
    sem_V(&sh->mutex);

    int got;
    if (sh->cfg.dwell_ms == DWELL_INF) {
        sem_P(&sh->all_aboard);
        got = 1;
    } else {
        struct timespec dl;
        clock_gettime(CLOCK_REALTIME, &dl);
        long long ns = dl.tv_nsec + (long long)(sh->cfg.dwell_ms * 1e6);
        dl.tv_sec += (time_t)(ns / 1000000000LL);
        dl.tv_nsec = (long)(ns % 1000000000LL);
        got = sem_P_until(&sh->all_aboard, &dl);
    }

    sem_P(&sh->mutex);
    if (!got) {
        if (sh->go_signalled) {

            sem_P(&sh->all_aboard);
        } else if (sh->load == 0 && !ending(sh)) {
            sh->want_any = 1;
            sem_V(&sh->mutex);
            sem_P(&sh->all_aboard);
            sem_P(&sh->mutex);
        }
    }

    sh->go_signalled = 1;
    sem_V(&sh->mutex);
    return trip;
}

static int sem_train_depart(shm_t *sh, int m, int trip)
{
    sem_P(&sh->mutex);
    int load = close_trip(sh, trip);
    sem_V(&sh->mutex);
    sem_V(&sh->turn_s[(m + 1) % sh->cfg.trains]);
    return load;
}

static void sem_train_unload(shm_t *sh, int m, int riders)
{
    for (int i = 0; i < riders; i++)
        sem_V(&sh->unload[m]);
    sem_P(&sh->all_off[m]);
}

static void sem_gen_finished(shm_t *sh)
{
    sem_P(&sh->mutex);
    sh->gen_done = 1;
    sem_check_go(sh);
    sem_V(&sh->mutex);
}

/* ==== END SEM ==== */

/* ==== BEGIN MONITOR ==== */

static void mon_wake_one(shm_t *sh)
{
    if (sh->waiting[PRIO] > 0 && seat_for(sh, PRIO))
        cond_signal(&sh->mon, &sh->c_board[PRIO]);
    else if (sh->waiting[NORM] > 0 && seat_for(sh, NORM))
        cond_signal(&sh->mon, &sh->c_board[NORM]);
}

static int mon_board(shm_t *sh, int p, int cls)
{
    mon_enter(&sh->mon);
    if (sh->waiting[cls] > 0 || !seat_for(sh, cls)) {
        sh->waiting[cls]++;
        do cond_wait(&sh->mon, &sh->c_board[cls]);
        while (!seat_for(sh, cls));
        sh->waiting[cls]--;
    }
    int seat = seat_for(sh, cls);
    take_seat(sh, seat, cls);
    int train = sh->boarding_train;
    record_boarding(sh, p, sh->cur_trip, train, seat, now_ns());
    mon_wake_one(sh);
    if (sh->load == sh->cfg.capacity || ending(sh) || sh->want_any)
        cond_signal(&sh->mon, &sh->c_full);
    mon_leave(&sh->mon);
    return train;
}

static void mon_alight(shm_t *sh, int p, int train)
{
    mon_enter(&sh->mon);
    if (!sh->at_dest[train]) {
        sh->wait_alight[train]++;
        while (!sh->at_dest[train])
            cond_wait(&sh->mon, &sh->c_unload[train]);
        sh->wait_alight[train]--;
    }
    sh->pass[p].alight_ns = now_ns();
    if (--sh->onboard[train] == 0)
        cond_signal(&sh->mon, &sh->c_all_off[train]);
    mon_leave(&sh->mon);
}

static int mon_train_arrive(shm_t *sh, int m)
{
    mon_enter(&sh->mon);
    while (sh->turn != m)
        cond_wait(&sh->mon, &sh->c_turn[m]);
    if (ending(sh)) {
        sh->turn = (m + 1) % sh->cfg.trains;
        cond_signal(&sh->mon, &sh->c_turn[sh->turn]);
        mon_leave(&sh->mon);
        return -1;
    }
    int trip = open_trip(sh, m);
    mon_wake_one(sh);
    if (!(sh->load == sh->cfg.capacity || ending(sh))) {
        if (sh->cfg.dwell_ms == DWELL_INF) {
            while (!(sh->load == sh->cfg.capacity || ending(sh)))
                cond_wait(&sh->mon, &sh->c_full);
        } else if (!cond_timedwait(&sh->mon, &sh->c_full, sh->cfg.dwell_ms)
                   && sh->load == 0 && !ending(sh)) {
            sh->want_any = 1;
            while (sh->load == 0 && !ending(sh))
                cond_wait(&sh->mon, &sh->c_full);
        }
    }
    mon_leave(&sh->mon);
    return trip;
}

static int mon_train_depart(shm_t *sh, int m, int trip)
{
    mon_enter(&sh->mon);
    int load = close_trip(sh, trip);
    sh->turn = (m + 1) % sh->cfg.trains;
    cond_signal(&sh->mon, &sh->c_turn[sh->turn]);
    mon_leave(&sh->mon);
    return load;
}

static void mon_train_unload(shm_t *sh, int m)
{
    mon_enter(&sh->mon);
    sh->at_dest[m] = 1;
    while (sh->wait_alight[m] > 0)
        cond_signal(&sh->mon, &sh->c_unload[m]);
    while (sh->onboard[m] > 0)
        cond_wait(&sh->mon, &sh->c_all_off[m]);
    sh->at_dest[m] = 0;
    mon_leave(&sh->mon);
}

static void mon_gen_finished(shm_t *sh)
{
    mon_enter(&sh->mon);
    sh->gen_done = 1;
    if (sh->doors_open && ending(sh))
        cond_signal(&sh->mon, &sh->c_full);
    mon_leave(&sh->mon);
}

/* ==== END MONITOR ==== */

/* ==== BEGIN NOSYNC ==== */

static int nosync_board(shm_t *sh, int p)
{
    long long give_up = now_ns() + NOSYNC_GIVEUP_MS * 1000000LL;
    while (now_ns() < give_up) {
        if (sh->doors_open) {
            int train = sh->boarding_train, trip = sh->cur_trip;
            if (train >= 0 && trip >= 0) {
                int n = sh->trips[trip].load;
                sched_yield();
                sh->trips[trip].load = n + 1;
                sh->onboard[train]++;
                sh->seated_total++;
                record_boarding(sh, p, trip, train, SEAT_NORMAL, now_ns());
                return train;
            }
        }
        sleep_us(NOSYNC_POLL_US);
    }
    return -1;
}

static void nosync_alight(shm_t *sh, int p, int train)
{
    long long give_up = now_ns() + NOSYNC_GIVEUP_MS * 1000000LL;
    while (!sh->at_dest[train] && now_ns() < give_up)
        sleep_us(NOSYNC_POLL_US);
    sh->pass[p].alight_ns = now_ns();
    int n = sh->onboard[train];
    sched_yield();
    sh->onboard[train] = n - 1;
}

static int nosync_train_arrive(shm_t *sh, int m)
{
    if (sh->stop) return -1;
    int trip = sh->ntrips;
    sched_yield();
    sh->ntrips = trip + 1;
    sh->trips[trip].train = m;
    sh->trips[trip].open_ns = now_ns();
    sh->trips[trip].load = 0;
    sh->cur_trip = trip;
    sh->boarding_train = m;
    sh->doors_open = 1;
    double d = sh->cfg.dwell_ms == DWELL_INF ? 10.0 : sh->cfg.dwell_ms;
    sleep_us((long)(d * 1000));
    return trip;
}

static int nosync_train_depart(shm_t *sh, int trip)
{
    sh->doors_open = 0;
    sh->boarding_train = NO_TRAIN;
    sh->trips[trip].close_ns = now_ns();
    sh->trips[trip].departed = sh->trips[trip].load > 0;
    return sh->trips[trip].load;
}

static void nosync_train_unload(shm_t *sh, int m)
{
    long long give_up = now_ns() + NOSYNC_UNLOAD_MS * 1000000LL;
    sh->at_dest[m] = 1;
    while (sh->onboard[m] > 0 && now_ns() < give_up)
        sleep_us(NOSYNC_POLL_US);
    sh->at_dest[m] = 0;
}
/* ==== END NOSYNC ==== */

int st_board(shm_t *sh, int p, int cls)
{
    switch (sh->cfg.mode) {
    case MODE_NOSYNC:  return nosync_board(sh, p);
    case MODE_SEM:     return sem_board(sh, p, cls);
    case MODE_MONITOR: return mon_board(sh, p, cls);
    }
    return -1;
}

void st_alight(shm_t *sh, int p, int train)
{
    switch (sh->cfg.mode) {
    case MODE_NOSYNC:  nosync_alight(sh, p, train); break;
    case MODE_SEM:     sem_alight(sh, p, train);    break;
    case MODE_MONITOR: mon_alight(sh, p, train);    break;
    }
}

int st_train_arrive(shm_t *sh, int m)
{
    switch (sh->cfg.mode) {
    case MODE_NOSYNC:  return nosync_train_arrive(sh, m);
    case MODE_SEM:     return sem_train_arrive(sh, m);
    case MODE_MONITOR: return mon_train_arrive(sh, m);
    }
    return -1;
}

int st_train_depart(shm_t *sh, int m, int trip)
{
    switch (sh->cfg.mode) {
    case MODE_NOSYNC:  return nosync_train_depart(sh, trip);
    case MODE_SEM:     return sem_train_depart(sh, m, trip);
    case MODE_MONITOR: return mon_train_depart(sh, m, trip);
    }
    return 0;
}

void st_train_unload(shm_t *sh, int m, int riders)
{
    switch (sh->cfg.mode) {
    case MODE_NOSYNC:  nosync_train_unload(sh, m);        break;
    case MODE_SEM:     sem_train_unload(sh, m, riders);   break;
    case MODE_MONITOR: mon_train_unload(sh, m);           break;
    }
}

void st_created(shm_t *sh)
{
    switch (sh->cfg.mode) {
    case MODE_NOSYNC:  sh->created++; break;
    case MODE_SEM:     sem_P(&sh->mutex); sh->created++; sem_V(&sh->mutex); break;
    case MODE_MONITOR: mon_enter(&sh->mon); sh->created++; mon_leave(&sh->mon); break;
    }
}

void st_gen_finished(shm_t *sh)
{
    switch (sh->cfg.mode) {
    case MODE_NOSYNC:  sh->gen_done = 1;     break;
    case MODE_SEM:     sem_gen_finished(sh); break;
    case MODE_MONITOR: mon_gen_finished(sh); break;
    }
}
