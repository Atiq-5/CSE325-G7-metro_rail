#include "common.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

long long now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void sleep_us(long us)
{
    if (us <= 0) return;
    struct timespec req = { us / 1000000L, (us % 1000000L) * 1000L };
    while (nanosleep(&req, &req) == -1 && errno == EINTR)
        ;
}

void vlog(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof buf) n = (int)sizeof buf - 1;
    if (write(STDOUT_FILENO, buf, (size_t)n) < 0) {   }
}

void announce(int fd, const char *fmt, ...)
{
    if (fd < 0) return;
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 2) n = (int)sizeof buf - 2;
    buf[n++] = '\n';
    ssize_t w;
    do { w = write(fd, buf, (size_t)n); } while (w == -1 && errno == EINTR);
}

const char *mode_name(sync_mode_t m)
{
    switch (m) {
    case MODE_NOSYNC:  return "nosync";
    case MODE_SEM:     return "sem";
    case MODE_MONITOR: return "monitor";
    }
    return "?";
}

static int g_failed;

static void check_line(int ok, const char *name, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static void check_line(int ok, const char *name, const char *fmt, ...)
{
    char details[220];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(details, sizeof details, fmt, ap);
    va_end(ap);
    printf("CHECK %s: %s (%s)\n", name, ok ? "PASS" : "FAIL", details);
    if (!ok) g_failed++;
}

static const trip_rec_t *g_trips;
static int by_close(const void *a, const void *b)
{
    long long x = g_trips[*(const int *)a].close_ns;
    long long y = g_trips[*(const int *)b].close_ns;
    return (x > y) - (x < y);
}

int report_results(shm_t *sh, double elapsed_s, const char *shm_name,
                   const char *fifo_name, size_t size)
{
    config_t cfg = sh->cfg;
    const char *mname = mode_name(cfg.mode);
    int K = cfg.capacity, M = cfg.trains;
    int ntrips = sh->ntrips < MAX_PASSENGERS + 64 ? sh->ntrips : MAX_PASSENGERS + 64;
    int created = sh->created;

    int *riders = calloc((size_t)ntrips + 1, sizeof(int));
    long long *last_off = calloc((size_t)ntrips + 1, sizeof(long long));
    int *order = malloc(sizeof(int) * ((size_t)ntrips + 1));
    if (!riders || !last_off || !order) die("calloc");
    long rode = 0, twice = 0, closed_door = 0, never_off = 0;
    double wsum = 0, wmax = 0, wsum_c[NCLASS] = { 0 };
    long cnt_c[NCLASS] = { 0 };
    long sem_ops = sh->coord_st.sem_ops + sh->gen_st.sem_ops;
    for (int m = 0; m < M; m++) sem_ops += sh->train_st[m].sem_ops;

    for (int p = 0; p < created; p++) {
        const pass_rec_t *r = &sh->pass[p];
        sem_ops += r->sem_ops;
        if (r->rides >= 1) rode++;
        if (r->rides > 1) twice++;
        if (r->rides < 1 || r->trip < 0 || r->trip >= ntrips) continue;
        const trip_rec_t *t = &sh->trips[r->trip];
        riders[r->trip]++;
        if (r->board_ns < t->open_ns ||
            (t->close_ns && r->board_ns > t->close_ns))
            closed_door++;
        if (r->alight_ns == 0) never_off++;
        if (r->alight_ns > last_off[r->trip]) last_off[r->trip] = r->alight_ns;
        double w = (r->board_ns - r->arrive_ns) / 1e6;
        wsum += w;
        if (w > wmax) wmax = w;
        wsum_c[r->cls] += w;
        cnt_c[r->cls]++;
    }
    long stranded = created - rode;

    long departures = 0, overloaded = 0, max_load = 0, nd = 0;
    double lf_sum = 0;
    for (int t = 0; t < ntrips; t++) {
        if (riders[t] == 0) continue;
        departures++;
        lf_sum += (double)riders[t] / K;
        if (riders[t] > K) overloaded++;
        if (riders[t] > max_load) max_load = riders[t];
        order[nd++] = t;
    }

    g_trips = sh->trips;
    qsort(order, (size_t)nd, sizeof(int), by_close);
    long order_viol = 0;
    for (long k = 0; k < nd; k++)
        if (sh->trips[order[k]].train != (int)(k % M)) order_viol++;

    long barrier_viol = 0;
    for (long k = 0; k < nd; k++) {
        int t = order[k], m = sh->trips[t].train;
        for (int u = t + 1; u < ntrips; u++) {
            if (sh->trips[u].train != m || sh->trips[u].open_ns <
                sh->trips[t].close_ns) continue;
            if (last_off[t] > sh->trips[u].open_ns) barrier_viol++;
            break;
        }
    }
    barrier_viol += never_off;
    long resv = sh->reserved_viol;
    long announcements = sh->announcements;
    free(riders); free(last_off); free(order);

    ipc_destroy(sh, shm_name, fifo_name, size);
    int clean = ipc_gone(shm_name, fifo_name);

    double avg = rode ? wsum / rode : 0;
    double lf = departures ? lf_sum / departures : 0;
    double thr = elapsed_s > 0 ? rode / elapsed_s : 0;
    double semper = rode ? (double)sem_ops / rode : 0;
    long violations = overloaded + closed_door + stranded + twice +
                      order_viol + barrier_viol + resv + (clean ? 0 : 1);

    char dwell[32];
    if (cfg.dwell_ms == DWELL_INF) snprintf(dwell, sizeof dwell, "inf");
    else snprintf(dwell, sizeof dwell, "%g", cfg.dwell_ms);
    printf("=== Metro summary: mode=%s N=%d M=%d K=%d P=%d D=%s%s gap=0-%dms "
           "seed=%u ===\n", mname, created, M, K, cfg.reserved, dwell,
           cfg.dwell_ms == DWELL_INF ? "" : "ms",
           cfg.gap_ms, cfg.seed);
    printf("elapsed             : %.3f s\n", elapsed_s);
    printf("passengers rode     : %ld of %d (%ld stranded)\n", rode, created,
           stranded);
    printf("throughput          : %.1f passengers/s\n", thr);
    printf("wait (arrive->board): avg %.3f ms, max %.3f ms "
           "(priority avg %.3f, others avg %.3f)\n", avg, wmax,
           cnt_c[PRIO] ? wsum_c[PRIO] / cnt_c[PRIO] : 0,
           cnt_c[NORM] ? wsum_c[NORM] / cnt_c[NORM] : 0);
    printf("departures          : %ld, avg load factor %.2f, max load %ld/%d\n",
           departures, lf, max_load, K);
    printf("announcements       : %ld lines on the display\n", announcements);
    printf("semaphore ops       : %ld (%.2f per passenger)\n", sem_ops, semper);

    g_failed = 0;
    check_line(overloaded == 0 && closed_door == 0, "capacity",
               "%s: max load %ld/%d, %ld overloaded departures, %ld "
               "boardings with closed doors", mname, max_load, K,
               overloaded, closed_door);
    check_line(rode == created && twice == 0, "rode_once",
               "%s: %ld of %d rode, %ld stranded, %ld rode twice", mname,
               rode, created, stranded, twice);
    check_line(order_viol == 0, "order",
               "%s: %ld of %ld departures out of the order 0..%d", mname,
               order_viol, departures, M - 1);
    check_line(barrier_viol == 0, "barrier",
               "%s: %ld boardings started before the last rider got off",
               mname, barrier_viol);
    if (cfg.mode == MODE_NOSYNC)
        check_line(1, "reserved", "%s: reserved seats not handled, not "
                   "checked", mname);
    else
        check_line(resv == 0, "reserved",
                   "%s: %ld reserved seats given to others while a priority "
                   "passenger waited", mname, resv);
    check_line(clean, "ipc_clean", "%s: %s and %s removed", mname, shm_name,
               fifo_name);
    fflush(stdout);

    if (cfg.csv_path[0]) {
        struct stat sb;
        int header = stat(cfg.csv_path, &sb) != 0 || sb.st_size == 0;
        FILE *f = fopen(cfg.csv_path, "a");
        if (f == NULL) {
            perror("fopen csv");
        } else {
            if (header)
                fprintf(f, "group,experiment,mode,param_name,param_value,run,"
                           "elapsed_s,ops,throughput_ops_s,avg_wait_ms,"
                           "max_wait_ms,violations,overloaded,"
                           "avg_load_factor,departures,stranded,max_load,"
                           "closed_door,order_violations,barrier_violations,"
                           "reserved_violations,rode_twice,sem_ops,"
                           "sem_ops_per_op,N,M,K,P,D_ms,gap_ms,"
                           "announcements,checks_failed\n");
            fprintf(f, "%d,%s,%s,%s,%s,%d,%.6f,%ld,%.3f,%.4f,%.4f,%ld,%ld,"
                       "%.4f,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.3f,%d,%d,"
                       "%d,%d,%s,%d,%ld,%d\n",
                    GROUP_ID, cfg.experiment, mname, cfg.param_name,
                    cfg.param_value, cfg.run, elapsed_s, rode, thr, avg, wmax,
                    violations, overloaded, lf, departures, stranded,
                    max_load, closed_door, order_viol, barrier_viol, resv,
                    twice, sem_ops, semper, created, M, K, cfg.reserved,
                    dwell, cfg.gap_ms,
                    announcements, g_failed);
            fclose(f);
        }
    }
    return g_failed;
}
