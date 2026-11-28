#ifndef COMMON_H
#define COMMON_H

#include <limits.h>
#include <semaphore.h>
#include <signal.h>
#include <stddef.h>
#include <sys/types.h>

#include "monitor.h"

#define GROUP_ID         7
#define SHM_PREFIX       "/cse325_g7_shm_"
#define FIFO_PREFIX      "/tmp/cse325_g7_display_"
#define MAX_TRAINS       8
#define MAX_CAPACITY     200
#define MAX_PASSENGERS   20000
#define NO_TRAIN         (-1)
#define DWELL_INF        (-1.0)

enum { PRIO = 0, NORM = 1, NCLASS = 2 };
enum { SEAT_NONE = 0, SEAT_NORMAL = 1, SEAT_RESERVED = 2 };

#define NOSYNC_POLL_US   100
#define NOSYNC_GIVEUP_MS 3000
#define NOSYNC_UNLOAD_MS 50

typedef enum { MODE_NOSYNC = 0, MODE_SEM, MODE_MONITOR } sync_mode_t;

typedef struct {
    sync_mode_t mode;
    int    passengers;
    int    trains;
    int    capacity;
    int    reserved;
    double dwell_ms;
    int    gap_ms;
    int    travel_ms;
    int    return_ms;
    int    prio_pct;
    double seconds;
    unsigned seed;
    int    verbose;
    int    run;
    char   experiment[32];
    char   param_name[32];
    char   param_value[32];
    char   csv_path[256];
} config_t;

typedef struct {
    int       cls;
    int       trip;
    int       train;
    int       seat;
    int       rides;
    long long arrive_ns;
    long long board_ns;
    long long alight_ns;
    long      sem_ops;
} pass_rec_t;

typedef struct {
    int       train;
    int       load;
    int       departed;
    long long open_ns;
    long long close_ns;
} trip_rec_t;

typedef struct {
    int       trip, train, seat;
    long long t_ns;
} ticket_t;

typedef struct {
    ticket_t  t[MAX_PASSENGERS];
    int       head, count;
} ticket_q_t;

typedef struct {
    long sem_ops;
} proc_stats_t;

typedef struct {
    config_t  cfg;

    int       doors_open;
    int       boarding_train;
    int       cur_trip;
    int       load;
    int       res_taken;
    int       waiting[NCLASS];
    int       go_signalled;
    int       want_any;
    int       created;
    int       gen_done;
    int       seated_total;
    int       onboard[MAX_TRAINS];
    int       at_dest[MAX_TRAINS];
    int       wait_alight[MAX_TRAINS];
    int       turn;
    int       ntrips;
    volatile int stop;

    sem_t     mutex;
    sem_t     board_q[NCLASS];
    sem_t     all_aboard;
    sem_t     unload[MAX_TRAINS];
    sem_t     all_off[MAX_TRAINS];
    sem_t     turn_s[MAX_TRAINS];
    ticket_q_t tickets[NCLASS];

    monitor_t mon;
    cond_t    c_board[NCLASS];
    cond_t    c_full;
    cond_t    c_turn[MAX_TRAINS];
    cond_t    c_unload[MAX_TRAINS];
    cond_t    c_all_off[MAX_TRAINS];

    long long t0_ns;
    long long gen_done_ns;
    long      announcements;
    proc_stats_t train_st[MAX_TRAINS];
    proc_stats_t gen_st;
    proc_stats_t coord_st;
    long      reserved_viol;

    trip_rec_t trips[MAX_PASSENGERS + 64];
    pass_rec_t pass[];
} shm_t;

extern long g_sem_ops;
extern volatile sig_atomic_t g_stop;
extern void (*g_on_stop)(void);
void sem_P(sem_t *s);
void sem_V(sem_t *s);
int  sem_P_until(sem_t *s, const struct timespec *abs_realtime);
void die(const char *what);
shm_t *ipc_create(const config_t *cfg, char *shm_name, char *fifo_name,
                  size_t namelen, size_t *size_out);
void  ipc_destroy(shm_t *sh, const char *shm_name, const char *fifo_name,
                  size_t size);
int   ipc_gone(const char *shm_name, const char *fifo_name);

int  st_board(shm_t *sh, int p, int cls);
void st_alight(shm_t *sh, int p, int train);
int  st_train_arrive(shm_t *sh, int m);
int  st_train_depart(shm_t *sh, int m, int trip);
void st_train_unload(shm_t *sh, int m, int riders);
void st_created(shm_t *sh);
void st_gen_finished(shm_t *sh);

void generator_main(shm_t *sh);
void passenger_main(shm_t *sh, int p, int cls);
void train_main(shm_t *sh, int m, int fifo_fd);
void display_main(shm_t *sh, const char *fifo_name);

long long now_ns(void);
void sleep_us(long us);
void vlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void announce(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
const char *mode_name(sync_mode_t m);
int  report_results(shm_t *sh, double elapsed_s, const char *shm_name,
                    const char *fifo_name, size_t size);

#endif
