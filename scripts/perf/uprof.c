/*
 * Lightweight ITIMER_PROF flat-PC sampler for hosts where
 * kernel.perf_event_paranoid blocks `perf record`. LD_PRELOAD into a binary,
 * samples at ~10 kHz after a warmup, and dumps hits on SIGUSR1 / atexit.
 *
 * This records interrupted program counters only (no call stacks — backtrace()
 * is not async-signal-safe). Prefer `perf record -g` when PMU recording works.
 * Symbolize offline with `eu-addr2line -f -C -e <binary> <pc>`.
 *
 * Build: cc -O2 -shared -fPIC -o uprof.so uprof.c -ldl -lpthread
 * Run:   UPROF_WARMUP_S=4 UPROF_OUT=/tmp/uprof.txt LD_PRELOAD=./uprof.so ./bin
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unistd.h>

enum { UPROF_BUCKETS = 4096 };

struct sample {
  _Atomic(uintptr_t) pc;   /* 0 = empty; claim with CAS */
  _Atomic(uint64_t) hits;
};

static struct sample g_buckets[UPROF_BUCKETS];
static atomic_int g_armed;
static atomic_int g_dump_req;
static atomic_int g_dumping;
static int g_warmup_s = 4;
static int g_hz = 10000;

static unsigned bucket_for(uintptr_t pc) {
  uintptr_t x = pc;
  x ^= x >> 17;
  x *= 0x9e3779b97f4a7c15ull;
  return (unsigned)(x % UPROF_BUCKETS);
}

static void on_prof(int sig, siginfo_t* info, void* uctx) {
  (void)sig;
  (void)info;
  if (!atomic_load_explicit(&g_armed, memory_order_relaxed)) {
    return;
  }
  ucontext_t* uc = (ucontext_t*)uctx;
#if defined(__x86_64__)
  uintptr_t pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
  uintptr_t pc = (uintptr_t)uc->uc_mcontext.pc;
#else
  uintptr_t pc = 0;
#endif
  if (pc == 0) {
    return;
  }
  unsigned i = bucket_for(pc);
  for (unsigned n = 0; n < UPROF_BUCKETS; ++n) {
    unsigned idx = (i + n) % UPROF_BUCKETS;
    uintptr_t expected = 0;
    uintptr_t cur = atomic_load_explicit(&g_buckets[idx].pc, memory_order_relaxed);
    if (cur == pc) {
      atomic_fetch_add_explicit(&g_buckets[idx].hits, 1, memory_order_relaxed);
      return;
    }
    if (cur == 0 &&
        atomic_compare_exchange_strong_explicit(&g_buckets[idx].pc, &expected, pc,
                                                memory_order_acq_rel,
                                                memory_order_relaxed)) {
      atomic_fetch_add_explicit(&g_buckets[idx].hits, 1, memory_order_relaxed);
      return;
    }
    if (expected == pc) {
      atomic_fetch_add_explicit(&g_buckets[idx].hits, 1, memory_order_relaxed);
      return;
    }
  }
}

static FILE* dump_stream(void) {
  const char* path = getenv("UPROF_OUT");
  if (path && *path) {
    FILE* f = fopen(path, "w");
    if (f) {
      return f;
    }
  }
  return stderr;
}

static void dump_samples_locked(void) {
  FILE* out = dump_stream();
  /* hits  runtime_pc  +file_offset  dynsym  (object)
   * file_offset = runtime_pc - dli_fbase — correct input for eu-addr2line on PIE. */
  fprintf(out,
          "uprof: flat PC samples (hits runtime_pc +file_off sym obj)\n"
          "uprof: symbolize: eu-addr2line -f -C -e <bin> <file_off>\n");
  for (unsigned i = 0; i < UPROF_BUCKETS; ++i) {
    uint64_t hits = atomic_load_explicit(&g_buckets[i].hits, memory_order_relaxed);
    uintptr_t pc = atomic_load_explicit(&g_buckets[i].pc, memory_order_relaxed);
    if (hits == 0 || pc == 0) {
      continue;
    }
    Dl_info info;
    const char* sym = "??";
    const char* obj = "??";
    uintptr_t base = 0;
    uintptr_t off = pc;
    if (dladdr((void*)pc, &info)) {
      if (info.dli_sname) {
        sym = info.dli_sname;
      }
      if (info.dli_fname) {
        obj = info.dli_fname;
      }
      if (info.dli_fbase) {
        base = (uintptr_t)info.dli_fbase;
        off = pc - base;
      }
    }
    fprintf(out, "%10llu  0x%llx  +0x%llx  %s (%s)\n",
            (unsigned long long)hits, (unsigned long long)pc,
            (unsigned long long)off, sym, obj);
  }
  fflush(out);
  if (out != stderr) {
    fclose(out);
  }
}

static void dump_samples(void) {
  int expected = 0;
  if (!atomic_compare_exchange_strong(&g_dumping, &expected, 1)) {
    return; /* another dump in progress */
  }
  dump_samples_locked();
  atomic_store(&g_dumping, 0);
}

/* Wait out any in-flight dump, then write the final profile. */
static void dump_samples_force(void) {
  for (;;) {
    int expected = 0;
    if (atomic_compare_exchange_strong(&g_dumping, &expected, 1)) {
      break;
    }
    usleep(1000);
  }
  dump_samples_locked();
  atomic_store(&g_dumping, 0);
}

static void on_usr1(int sig) {
  (void)sig;
  atomic_store_explicit(&g_dump_req, 1, memory_order_relaxed);
}

static void* dumper(void* arg) {
  (void)arg;
  if (g_warmup_s > 0) {
    sleep((unsigned)g_warmup_s);
  }
  atomic_store_explicit(&g_armed, 1, memory_order_release);
  for (;;) {
    if (atomic_exchange_explicit(&g_dump_req, 0, memory_order_acq_rel)) {
      dump_samples();
    }
    usleep(200000);
  }
  return NULL;
}

static void on_exit_dump(void) {
  /* Stop the timer first so SIGPROF cannot race the final dump. */
  struct itimerval it = {0};
  setitimer(ITIMER_PROF, &it, NULL);
  atomic_store_explicit(&g_armed, 0, memory_order_relaxed);
  /* Force so we never skip the final write if a USR1 dump just started. */
  dump_samples_force();
}

static int parse_nonneg(const char* s, int* out) {
  if (!s || !*s) {
    return 0;
  }
  char* end = NULL;
  errno = 0;
  long v = strtol(s, &end, 10);
  if (errno || end == s || *end != '\0' || v < 0 || v > 86400) {
    return -1;
  }
  *out = (int)v;
  return 0;
}

__attribute__((constructor)) static void uprof_init(void) {
  const char* w = getenv("UPROF_WARMUP_S");
  const char* h = getenv("UPROF_HZ");
  if (w && *w) {
    if (parse_nonneg(w, &g_warmup_s) != 0) {
      fprintf(stderr, "uprof: invalid UPROF_WARMUP_S='%s' (need 0..86400)\n", w);
      g_warmup_s = 4;
    }
  }
  if (h && *h) {
    if (parse_nonneg(h, &g_hz) != 0) {
      fprintf(stderr, "uprof: invalid UPROF_HZ='%s'\n", h);
      g_hz = 10000;
    }
  }
  if (g_hz < 100) {
    g_hz = 100;
  }
  if (g_hz > 100000) {
    g_hz = 100000;
  }

  /* Only SIGPROF + SIGUSR1. Do not steal SIGTERM/SIGINT — TerminalGuard and
   * normal process teardown must keep ownership of those signals. */
  struct sigaction sa = {0};
  sa.sa_sigaction = on_prof;
  sa.sa_flags = SA_RESTART | SA_SIGINFO;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGPROF, &sa, NULL);

  struct sigaction su = {0};
  su.sa_handler = on_usr1;
  su.sa_flags = SA_RESTART;
  sigemptyset(&su.sa_mask);
  sigaction(SIGUSR1, &su, NULL);

  pthread_t th;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  int rc = pthread_create(&th, &attr, dumper, NULL);
  pthread_attr_destroy(&attr);
  if (rc != 0) {
    fprintf(stderr, "uprof: pthread_create failed (%d); sampler disabled\n", rc);
    return;
  }

  struct itimerval it = {0};
  it.it_interval.tv_sec = 0;
  it.it_interval.tv_usec = 1000000 / g_hz;
  if (it.it_interval.tv_usec == 0) {
    it.it_interval.tv_usec = 1;
  }
  it.it_value = it.it_interval;
  setitimer(ITIMER_PROF, &it, NULL);
  atexit(on_exit_dump);

  fprintf(stderr, "uprof: armed hz=%d warmup_s=%d (SIGUSR1 to dump; flat PC only)\n",
          g_hz, g_warmup_s);
}
