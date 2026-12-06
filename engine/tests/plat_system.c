/* SPDX-License-Identifier: GPL-3.0-or-later
   Copyright 2026 the NXAevora contributors */
/* The platform's system parts (plat_system_parts) and the log line that plat_system_info builds from them. */
#if defined(_WIN32)
#include "nx/runtime/platform/plat_win32.c"
#else
#include "nx/runtime/platform/plat_posix.c"
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void logf_(int lvl, const char* fmt, ...) {
    va_list ap;
    (void)lvl;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
void fatal(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}
void log_crash_mode(void) {}
void crash_report(void* host_pc, void* fault, int sig) {
    (void)host_pc;
    (void)fault;
    (void)sig;
}
#if defined(_WIN32)
/* plat_win32.c's threads note themselves to the profiler, which this test does not link */
void plat_prof_add_thread(HANDLE h) { (void)h; }
#endif

int main(void) {
    PlatSystemParts parts;
    char line[512];
    plat_system_parts(&parts);
    int missing = parts.os[0] == '\0' || parts.ram_bytes == 0;
    /* plat_posix.c leaves the CPU empty on Arm Linux and macOS, which name no model: assert it only where it fills */
#if defined(_WIN32) || defined(__FreeBSD__) || (defined(__linux__) && (defined(__x86_64__) || defined(__i386__)))
    missing = missing || parts.cpu[0] == '\0';
#endif
    if (missing) {
        fprintf(stderr, "plat_system_parts: os '%s', cpu '%s', ram %llu\n", parts.os, parts.cpu, parts.ram_bytes);
        return 1;
    }
    plat_system_info(line, sizeof line);
    if (strstr(line, parts.os) != line || strstr(line, parts.cpu) == NULL || strstr(line, " threads, ") == NULL ||
        strstr(line, " GB RAM") == NULL) {
        fprintf(stderr, "plat_system_info: '%s'\n", line);
        return 1;
    }
    puts("plat_system passed");
    return 0;
}
