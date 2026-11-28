#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static shm_t *g_sh;
static char   g_shm_name[64];
static char   g_fifo_name[64];
static size_t g_shm_size;
static pid_t  g_child[2 + MAX_TRAINS];
static int    g_nchild;
static pid_t  g_gen_pid;
static int    g_fifo_fd = -1;

static void on_sigint(int sig)
{
    (void)sig;
    g_stop = 1;
    if (g_gen_pid > 0) kill(-g_gen_pid, SIGKILL);
    for (int i = 0; i < g_nchild; i++)
        if (g_child[i] > 0) kill(g_child[i], SIGTERM);
}

static void emergency_stop(void)
{
    g_on_stop = NULL;
    if (g_gen_pid > 0) kill(-g_gen_pid, SIGKILL);
    for (int i = 0; i < g_nchild; i++) {
        if (g_child[i] <= 0) continue;
        kill(g_child[i], SIGTERM);
        while (waitpid(g_child[i], NULL, 0) == -1 && errno == EINTR)
            ;
        g_child[i] = 0;
    }
    if (g_fifo_fd >= 0) close(g_fifo_fd);
    ipc_destroy(g_sh, g_shm_name, g_fifo_name, g_shm_size);
    g_sh = NULL;
    const char msg[] = "\nmetro: interrupted - children stopped, IPC objects "
                       "removed\n";
    if (write(STDERR_FILENO, msg, sizeof msg - 1) < 0) {   }
    exit(130);
}

static void set_signal(int sig, void (*handler)(int))
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(sig, &sa, NULL) == -1) die("sigaction");
}

static void wait_child(int i)
{
    int status;
    while (waitpid(g_child[i], &status, 0) == -1) {
        if (errno != EINTR) die("waitpid");
        if (g_stop) emergency_stop();
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        fprintf(stderr, "warning: child %d (pid %d) ended abnormally\n",
                i, (int)g_child[i]);
    g_child[i] = 0;
    if (g_stop) emergency_stop();
}

static int spawn(int kind, int idx)
{
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid == -1) die("fork");
    if (pid == 0) {
        g_on_stop = NULL;
        g_sem_ops = 0;
        set_signal(SIGINT, SIG_DFL);
        set_signal(SIGTERM, SIG_DFL);
        set_signal(SIGHUP, SIG_DFL);
        if (kind == 0) {
            display_main(g_sh, g_fifo_name);
        } else if (kind == 1) {
            train_main(g_sh, idx, g_fifo_fd);
        } else {
            setpgid(0, 0);
            if (g_fifo_fd >= 0) close(g_fifo_fd);
            generator_main(g_sh);
        }
        _exit(0);
    }
    if (kind == 2) {
        setpgid(pid, pid);
        g_gen_pid = pid;
    }
    g_child[g_nchild] = pid;
    return g_nchild++;
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "usage: %s [options]\n"
        "  --mode=NAME        nosync | sem | monitor          (default sem)\n"
        "  --passengers=N     passenger processes             (default 400)\n"
        "  --items=N          same as --passengers\n"
        "  --seconds=T        passengers arrive for T seconds (max N)\n"
        "  --trains=M         train processes                 (default 2)\n"
        "  --capacity=K       seats per train                 (default 20)\n"
        "  --reserved=P       reserved seats of the K         (default 2)\n"
        "  --dwell-ms=D       dwell time in ms, or inf        (default 10)\n"
        "  --gap-ms=G         random 0..G ms between arrivals (default 2)\n"
        "  --travel-ms=T      to the next station             (default 5)\n"
        "  --return-ms=T      back to the platform            (default 5)\n"
        "  --prio-pct=X       %% of priority passengers        (default 10)\n"
        "  --seed=S           random seed                     (default 325)\n"
        "  --csv=FILE         append one result row to FILE\n"
        "  --experiment=NAME --param-name=X --param-value=V --run=K  CSV labels\n"
        "  --verbose          print every event and the display\n"
        "  --help             this message\n", prog);
}

static void parse_args(int argc, char **argv, config_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->mode = MODE_SEM;
    cfg->passengers = 400;
    cfg->trains = 2;
    cfg->capacity = 20;
    cfg->reserved = 2;
    cfg->dwell_ms = 10;
    cfg->gap_ms = 2;
    cfg->travel_ms = 5;
    cfg->return_ms = 5;
    cfg->prio_pct = 10;
    cfg->seed = 325;
    cfg->run = 1;
    strcpy(cfg->experiment, "-");
    strcpy(cfg->param_name, "-");
    strcpy(cfg->param_value, "-");

    enum { O_MODE = 1000, O_PASS, O_ITEMS, O_SECS, O_TRAINS, O_CAP, O_RES,
           O_DWELL, O_GAP, O_TRAVEL, O_RETURN, O_PRIO, O_SEED, O_CSV, O_EXP,
           O_PNAME, O_PVAL, O_RUN, O_VERB, O_HELP };
    static const struct option opts[] = {
        { "mode",        required_argument, 0, O_MODE   },
        { "passengers",  required_argument, 0, O_PASS   },
        { "items",       required_argument, 0, O_ITEMS  },
        { "seconds",     required_argument, 0, O_SECS   },
        { "trains",      required_argument, 0, O_TRAINS },
        { "capacity",    required_argument, 0, O_CAP    },
        { "reserved",    required_argument, 0, O_RES    },
        { "dwell-ms",    required_argument, 0, O_DWELL  },
        { "gap-ms",      required_argument, 0, O_GAP    },
        { "travel-ms",   required_argument, 0, O_TRAVEL },
        { "return-ms",   required_argument, 0, O_RETURN },
        { "prio-pct",    required_argument, 0, O_PRIO   },
        { "seed",        required_argument, 0, O_SEED   },
        { "csv",         required_argument, 0, O_CSV    },
        { "experiment",  required_argument, 0, O_EXP    },
        { "param-name",  required_argument, 0, O_PNAME  },
        { "param-value", required_argument, 0, O_PVAL   },
        { "run",         required_argument, 0, O_RUN    },
        { "verbose",     no_argument,       0, O_VERB   },
        { "help",        no_argument,       0, O_HELP   },
        { 0, 0, 0, 0 }
    };

    int ch;
    while ((ch = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (ch) {
        case O_MODE:
            if      (!strcmp(optarg, "nosync"))  cfg->mode = MODE_NOSYNC;
            else if (!strcmp(optarg, "sem"))     cfg->mode = MODE_SEM;
            else if (!strcmp(optarg, "monitor")) cfg->mode = MODE_MONITOR;
            else { fprintf(stderr, "unknown mode '%s'\n", optarg);
                   usage(argv[0]); exit(2); }
            break;
        case O_PASS: case O_ITEMS: cfg->passengers = atoi(optarg); break;
        case O_SECS:   cfg->seconds = atof(optarg); break;
        case O_TRAINS: cfg->trains = atoi(optarg); break;
        case O_CAP:    cfg->capacity = atoi(optarg); break;
        case O_RES:    cfg->reserved = atoi(optarg); break;
        case O_DWELL:
            if (!strcmp(optarg, "inf")) cfg->dwell_ms = DWELL_INF;
            else cfg->dwell_ms = atof(optarg);
            break;
        case O_GAP:    cfg->gap_ms = atoi(optarg); break;
        case O_TRAVEL: cfg->travel_ms = atoi(optarg); break;
        case O_RETURN: cfg->return_ms = atoi(optarg); break;
        case O_PRIO:   cfg->prio_pct = atoi(optarg); break;
        case O_SEED:   cfg->seed = (unsigned)strtoul(optarg, NULL, 10); break;
        case O_CSV:    snprintf(cfg->csv_path, sizeof cfg->csv_path, "%s", optarg); break;
        case O_EXP:    snprintf(cfg->experiment, sizeof cfg->experiment, "%s", optarg); break;
        case O_PNAME:  snprintf(cfg->param_name, sizeof cfg->param_name, "%s", optarg); break;
        case O_PVAL:   snprintf(cfg->param_value, sizeof cfg->param_value, "%s", optarg); break;
        case O_RUN:    cfg->run = atoi(optarg); break;
        case O_VERB:   cfg->verbose = 1; break;
        case O_HELP:   usage(argv[0]); exit(0);
        default:       usage(argv[0]); exit(2);
        }
    }
    if (optind < argc) { usage(argv[0]); exit(2); }

    const char *err = NULL;
    if (cfg->passengers < 1 || cfg->passengers > MAX_PASSENGERS) err = "--passengers out of range (1..20000)";
    else if (cfg->trains < 1 || cfg->trains > MAX_TRAINS)     err = "--trains out of range (1..8)";
    else if (cfg->capacity < 1 || cfg->capacity > MAX_CAPACITY) err = "--capacity out of range (1..200)";
    else if (cfg->reserved < 0 || cfg->reserved > cfg->capacity) err = "--reserved must be 0..K";
    else if (cfg->dwell_ms != DWELL_INF && cfg->dwell_ms <= 0)  err = "--dwell-ms must be > 0 or inf";
    else if (cfg->gap_ms < 0 || cfg->gap_ms > 1000)           err = "--gap-ms out of range (0..1000)";
    else if (cfg->travel_ms < 0 || cfg->return_ms < 0)        err = "--travel-ms/--return-ms must be >= 0";
    else if (cfg->prio_pct < 0 || cfg->prio_pct > 100)        err = "--prio-pct must be 0..100";
    else if (cfg->seconds < 0)                                err = "--seconds must be >= 0";
    if (err) { fprintf(stderr, "error: %s\n", err); usage(argv[0]); exit(2); }
}

int main(int argc, char **argv)
{
    config_t cfg;
    parse_args(argc, argv, &cfg);

    g_sh = ipc_create(&cfg, g_shm_name, g_fifo_name, sizeof g_shm_name,
                      &g_shm_size);
    g_on_stop = emergency_stop;
    set_signal(SIGINT, on_sigint);
    set_signal(SIGTERM, on_sigint);
    set_signal(SIGHUP, on_sigint);
    set_signal(SIGPIPE, SIG_IGN);

    g_sh->t0_ns = now_ns();
    int disp = spawn(0, 0);
    g_fifo_fd = open(g_fifo_name, O_WRONLY);
    if (g_fifo_fd == -1) die("open fifo");
    if (cfg.verbose)
        vlog("coordinator: mode=%s N=%d M=%d K=%d shm=%s fifo=%s\n",
             mode_name(cfg.mode), cfg.passengers, cfg.trains, cfg.capacity,
             g_shm_name, g_fifo_name);

    long long t_start = now_ns();
    g_sh->t0_ns = t_start;
    int first_train = g_nchild;
    for (int m = 0; m < cfg.trains; m++) spawn(1, m);
    int gen = spawn(2, 0);
    if (g_stop) emergency_stop();

    wait_child(gen);
    g_gen_pid = 0;
    long long t_end = now_ns();
    g_sh->stop = 1;
    for (int m = 0; m < cfg.trains; m++) wait_child(first_train + m);
    announce(g_fifo_fd, "All %d passengers done", g_sh->created);
    close(g_fifo_fd);
    g_fifo_fd = -1;
    wait_child(disp);
    g_sh->coord_st.sem_ops = g_sem_ops;

    g_on_stop = NULL;
    int failed = report_results(g_sh, (t_end - t_start) / 1e9, g_shm_name,
                                g_fifo_name, g_shm_size);
    g_sh = NULL;
    return failed ? 1 : 0;
}
