/*
 * Lightweight ITIMER_PROF sampler for hosts where kernel.perf_event_paranoid
 * blocks `perf record`. LD_PRELOAD into a release binary, samples at ~10 kHz
 * after a warmup, and dumps symbolized hits to stderr on exit / SIGUSR1.
 *
 * Build: cc -O2 -shared -fPIC -o uprof.so uprof.c -ldl -lpthread
 * Run:   UPROF_WARMUP_S=4 LD_PRELOAD=./uprof.so ./build/release/triage
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

enum { UPROF_BUCKETS = 4096, UPROF_STACK = 32 };

struct sample {
  void* pc;
  uint64_t hits;
};

static struct sample g_buckets[UPROF_BUCKETS];
static volatile sig_atomic_t g_armed;
static volatile sig_atomic_t g_dump_req;
static int g_warmup_s = 4;
static int g_hz = 10000;

static unsigned bucket_for(void* pc) {
  uintptr_t x = (uintptr_t)pc;
  x ^= x >> 17;
  x *= 0x9e3779b97f4a7c15ull;
  return (unsigned)(x % UPROF_BUCKETS);
}

static void on_prof(int sig, siginfo_t* info, void* uctx) {
  (void)sig;
  (void)info;
  if (!g_armed) {
    return;
  }
  ucontext_t* uc = (ucontext_t*)uctx;
#if defined(__x86_64__)
  void* pc = (void*)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
  void* pc = (void*)uc->uc_mcontext.pc;
#else
  void* pc = NULL;
#endif
  if (!pc) {
    return;
  }
  unsigned i = bucket_for(pc);
  for (unsigned n = 0; n < UPROF_BUCKETS; ++n) {
    unsigned idx = (i + n) % UPROF_BUCKETS;
    if (g_buckets[idx].pc == pc || g_buckets[idx].pc == NULL) {
      g_buckets[idx].pc = pc;
      g_buckets[idx].hits++;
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

static void dump_samples(void) {
  FILE* out = dump_stream();
  fprintf(out, "uprof: samples (pc hits)\n");
  for (unsigned i = 0; i < UPROF_BUCKETS; ++i) {
    if (g_buckets[i].hits == 0) {
      continue;
    }
    Dl_info info;
    const char* sym = "??";
    const char* obj = "??";
    if (dladdr(g_buckets[i].pc, &info)) {
      if (info.dli_sname) {
        sym = info.dli_sname;
      }
      if (info.dli_fname) {
        obj = info.dli_fname;
      }
    }
    fprintf(out, "%10llu  %p  %s (%s)\n",
            (unsigned long long)g_buckets[i].hits, g_buckets[i].pc, sym, obj);
  }
  fflush(out);
  if (out != stderr) {
    fclose(out);
  }
}

static void on_usr1(int sig) {
  (void)sig;
  g_dump_req = 1;
}

static void on_term(int sig) {
  (void)sig;
  dump_samples();
  _exit(0);
}

static void* dumper(void* arg) {
  (void)arg;
  sleep((unsigned)g_warmup_s);
  g_armed = 1;
  for (;;) {
    if (g_dump_req) {
      g_dump_req = 0;
      dump_samples();
    }
    usleep(200000);
  }
  return NULL;
}

static void on_exit_dump(void) {
  dump_samples();
}

__attribute__((constructor)) static void uprof_init(void) {
  const char* w = getenv("UPROF_WARMUP_S");
  const char* h = getenv("UPROF_HZ");
  if (w && *w) {
    g_warmup_s = atoi(w);
  }
  if (h && *h) {
    g_hz = atoi(h);
  }
  if (g_hz < 100) {
    g_hz = 100;
  }
  if (g_hz > 100000) {
    g_hz = 100000;
  }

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

  struct sigaction st = {0};
  st.sa_handler = on_term;
  st.sa_flags = 0;
  sigemptyset(&st.sa_mask);
  sigaction(SIGTERM, &st, NULL);
  sigaction(SIGINT, &st, NULL);

  struct itimerval it = {0};
  it.it_interval.tv_sec = 0;
  it.it_interval.tv_usec = 1000000 / g_hz;
  if (it.it_interval.tv_usec == 0) {
    it.it_interval.tv_usec = 1;
  }
  it.it_value = it.it_interval;
  setitimer(ITIMER_PROF, &it, NULL);

  pthread_t th;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_create(&th, &attr, dumper, NULL);
  pthread_attr_destroy(&attr);
  atexit(on_exit_dump);

  fprintf(stderr, "uprof: armed hz=%d warmup_s=%d (SIGUSR1 to dump)\n", g_hz,
          g_warmup_s);
}
