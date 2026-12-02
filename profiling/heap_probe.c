// Optional Linux/glibc allocation probe. Loaded only by profiling, never linked
// into nubols. Other executables inheriting LD_PRELOAD are ignored.
#define _GNU_SOURCE
#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static char output_directory[4096];
static void* sample_heap(void* unused) {
    (void)unused;
    char path[8192];
    snprintf(path, sizeof(path), "%s/heap-%ld.csv", output_directory, (long)getpid());
    char trim_request[8192];
    snprintf(trim_request, sizeof(trim_request), "%s/trim.request", output_directory);
    FILE* log = fopen(path, "w");
    if (!log) return NULL;
    setvbuf(log, NULL, _IONBF, 0);
    fprintf(log, "seconds,live_heap_bytes,free_heap_bytes,arena_bytes,mmap_bytes\n");
    struct timespec beginning, now;
    clock_gettime(CLOCK_MONOTONIC, &beginning);
    for (;;) {
        // Explicit profiling-only diagnostic: no request file means no trim.
        if (access(trim_request, F_OK) == 0) {
            malloc_trim(0);
            unlink(trim_request);
        }
        struct mallinfo2 heap = mallinfo2();
        clock_gettime(CLOCK_MONOTONIC, &now);
        double elapsed = now.tv_sec-beginning.tv_sec + (now.tv_nsec-beginning.tv_nsec)/1e9;
        fprintf(log, "%.3f,%zu,%zu,%zu,%zu\n", elapsed,
            heap.uordblks, heap.fordblks, heap.arena, heap.hblkhd);
        usleep(250000);
    }
    return NULL;
}
__attribute__((constructor)) static void start_probe(void) {
    char executable[4096];
    ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable)-1);
    if (length < 0) return;
    executable[length] = 0;
    const char* basename = strrchr(executable, '/');
    if (!basename || strcmp(basename+1, "nubols") != 0) return;
    const char* directory = getenv("PROFILE_HEAP_PROBE_DIR");
    if (!directory || !*directory || strlen(directory) >= sizeof(output_directory)) return;
    strcpy(output_directory, directory);
    pthread_t thread;
    if (pthread_create(&thread, NULL, sample_heap, NULL) == 0) pthread_detach(thread);
}
