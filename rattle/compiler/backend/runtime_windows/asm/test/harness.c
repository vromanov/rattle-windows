/* Changed in a fork of github.com/qubitpage/rattle-windows: see NOTICE. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include <intrin.h>
#include "imports.h"
#include "blobs.h"

extern long long linux_call(void *blob, void *iat, long long nr, long long a1, long long a2, long long a3,
                            long long a4, long long a5, long long a6);
extern long long clone_call(void *blob, void *iat, void *child_stack, void (*child_main)(void));

static uint64_t *iat;   /* cell[0]: emu.c's state, cell[1]: the TLS index, then the table */
static uint64_t *cell;
static unsigned char *disp;
static int failures;
#define SYS(nr,a,b,c,d,e,f) linux_call(disp, cell, nr, (long long)(a),(long long)(b),(long long)(c),(long long)(d),(long long)(e),(long long)(f))
#define CHECK(cond, ...) do { if (cond) printf("ok   "); else { printf("FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

static LONG WINAPI on_fault(EXCEPTION_POINTERS *e) {
    uint64_t a = (uint64_t)e->ExceptionRecord->ExceptionAddress;
    printf("FAULT code=%08lx at %llx (dispatch+0x%llx) info=%llx,%llx rsp=%llx rcx=%llx rdx=%llx r8=%llx r12=%llx r13=%llx r14=%llx r15=%llx\n",
        e->ExceptionRecord->ExceptionCode, a, a - (uint64_t)disp,
        e->ExceptionRecord->NumberParameters > 0 ? e->ExceptionRecord->ExceptionInformation[0] : 0,
        e->ExceptionRecord->NumberParameters > 1 ? e->ExceptionRecord->ExceptionInformation[1] : 0,
        e->ContextRecord->Rsp, e->ContextRecord->Rcx, e->ContextRecord->Rdx, e->ContextRecord->R8,
        e->ContextRecord->R12, e->ContextRecord->R13, e->ContextRecord->R14, e->ContextRecord->R15);
    fflush(stdout);
    ExitProcess(9);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void make_iat(void) {
    cell = VirtualAlloc(0, 4096, MEM_COMMIT|MEM_RESERVE, PAGE_READWRITE);
    iat = cell + 2;
    int slot = 0, dll = 0;
    for (int i = 0; i < IMPORT_COUNT; i++) {
        if (IMPORTS[i].dll != dll) { slot++; dll = IMPORTS[i].dll; }
        HMODULE m = LoadLibraryA(DLLS[IMPORTS[i].dll]);
        void *p = m ? (void*)GetProcAddress(m, IMPORTS[i].name) : 0;
        if (!p) printf("note: %s!%s missing\n", DLLS[IMPORTS[i].dll], IMPORTS[i].name);
        iat[slot++] = (uint64_t)p;
    }
}

/* W must lie on the thread's own, committed stack: Windows' __chkstk probes down from the TEB's
   stack limit, so a stack elsewhere faults. The tests run on a thread whose 4 MiB stack is committed. */
static void set_windows_stack(void) {
    volatile char here;
    uint64_t w = ((uint64_t)&here - 65536) & ~15ull;
    memset((void*)w, 0, 0x40);
    static DWORD index = 0xffffffff;       /* one slot for all the threads; the first call is the main thread's */
    if (index == 0xffffffff) cell[1] = index = TlsAlloc();
    TlsSetValue(index, (void*)w);
}

static volatile LONG child_ran;
static volatile LONG futex_word;
static void child_main(void) {
    InterlockedExchange(&child_ran, 1);
    InterlockedExchange(&futex_word, 1);
    SYS(202, &futex_word, 1 | 128, 1, 0, 0, 0);       // wake one
    SYS(60, 0, 0, 0, 0, 0, 0);                         // exit this thread
}

static volatile int linux_argc = -1;
static char linux_seen[512];
static int big_wanted;                  /* the start case: this many variables BIG00, BIG01, ... must all arrive whole */
static int halves_wanted;               /* the start case with half a pair in an argument and in a variable */
void __stdcall check_linux_stack(uint64_t *sp) {
    linux_argc = (int)sp[0];
    char **argv = (char**)(sp + 1);
    char **envp = argv + linux_argc + 1;
    int envc = 0; while (envp[envc]) envc++;
    char *last = envc ? envp[envc - 1] : argv[linux_argc - 1];
    char *path = last + strlen(last) + 1;
    uint64_t w = (uint64_t)TlsGetValue((DWORD)cell[1]);
    snprintf(linux_seen, sizeof linux_seen, "argc=%d argv0=%s argv1=%s envc=%d path=%s aux=%llu,%llu rlimit=%llu MiB sp16=%d",
             linux_argc, argv[0], linux_argc > 1 ? argv[1] : "-", envc, path,
             (unsigned long long)envp[envc + 1], (unsigned long long)envp[envc + 2],
             (unsigned long long)(((uint64_t*)w)[2] >> 20), (int)(((uint64_t)sp & 15) == 0));
    printf("prestart: %s\n", linux_seen); fflush(stdout);
    if (big_wanted) {
        int whole = 0;
        for (int i = 0; i < envc; i++)
            if (!strncmp(envp[i], "BIG", 3) && strlen(envp[i]) == 6 + (size_t)((envp[i][4] - '0') % 2 ? 90000 : 30000)) whole++;
        CHECK(whole == big_wanted, "start: %d of %d variables of 30,000 letters arrive whole", whole, big_wanted);
    }
    if (halves_wanted) {
        int argument = 0, variable = 0;
        for (int i = 1; i < linux_argc; i++) argument += !strcmp(argv[i], "x\xed\xa0\x80y\xf0\x9d\x84\x9e\xed\xb0\x80");
        for (int i = 0; i < envc; i++) variable += !strcmp(envp[i], "HALF=a\xed\xa0\x80z\xc4\x83\xe2\x82\xac");
        CHECK(argument == 1 && variable == 1, "start: half a pair arrives in an argument and in a variable as its own three bytes (%d, %d)", argument, variable);
    }
    ExitProcess(failures ? 1 : 0);
}

/* Files whose every word says which file and where: a read that gets the wrong file or place shows. */
#define MARKED 16
#define WORDS 16384
static volatile long torn, lost, raced_reads, closes;
static char marked_name[MARKED][32];
static int word_of(unsigned word, unsigned *file, unsigned *at) { *file = word >> 24; *at = word & 0xffffff; return *file < MARKED && *at < WORDS; }
/* Every word of the block is of one file, one after the other. */
static int one_piece(const unsigned *block, long long bytes) {
    unsigned file, at, f, a;
    if (bytes < 4 || bytes % 4 || !word_of(block[0], &file, &at)) return 0;
    for (long long i = 1; i < bytes / 4; i++) if (!word_of(block[i], &f, &a) || f != file || a != at + i) return 0;
    return 1;
}
/* Opens, reads in pieces, asks the size, closes: each thread on its own descriptors. */
static DWORD WINAPI loader(void *which) {
    set_windows_stack();
    static __thread unsigned block[1024];
    for (int turn = 0; turn < 300; turn++) {
        int file = (int)((long long)which * 7 + turn) % MARKED;
        unsigned char stx[256], st[144];
        long long fd = SYS(257, -100, marked_name[file], 0, 0, 0, 0);
        if (fd < 0) { InterlockedIncrement(&lost); continue; }
        if (SYS(5, fd, st, 0, 0, 0, 0) != 0 || *(uint64_t*)(st + 48) != WORDS * 4) InterlockedIncrement(&lost);
        unsigned expect = 0; long long n;
        while ((n = SYS(0, fd, block, sizeof block, 0, 0, 0)) > 0) {
            if (!one_piece(block, n) || block[0] != ((unsigned)file << 24 | expect)) InterlockedIncrement(&torn);
            expect += (unsigned)(n / 4);
        }
        if (expect != WORDS) InterlockedIncrement(&lost);
        if (SYS(332, -100, marked_name[file], 0, 0x7ff, stx, 0) != 0 || *(uint64_t*)(stx + 40) != WORDS * 4) InterlockedIncrement(&lost);
        if (SYS(3, fd, 0, 0, 0, 0, 0) != 0) InterlockedIncrement(&lost);
    }
    return 0;
}
/* Reads at offsets through one descriptor while another thread reads on through its duplicate: the position is one. */
static long long original, duplicate; static volatile long stop_reading;
static DWORD WINAPI at_offsets(void *u) {
    set_windows_stack();
    unsigned block[64];
    for (unsigned turn = 0; !stop_reading; turn++) {
        unsigned at = (turn * 977u) % (WORDS - 64);
        if (SYS(17, original, block, sizeof block, at * 4, 0, 0) != sizeof block || !one_piece(block, sizeof block) || (block[0] & 0xffffff) != at)
            InterlockedIncrement(&torn);
    }
    return 0;
}
/* Reads through a descriptor that another thread closes and opens again: each read is a whole piece of one file, or
   says that there is no such descriptor. */
static volatile long long contested;
static DWORD WINAPI reader_of_contested(void *u) {
    set_windows_stack();
    static __thread unsigned block[4096];
    while (!stop_reading) {
        long long n = SYS(17, contested, block, sizeof block, 0, 0, 0);
        if (n == -9) continue;
        if (n != sizeof block || !one_piece(block, n) || (block[0] & 0xffffff) != 0) InterlockedIncrement(&torn);
        InterlockedIncrement(&raced_reads);
    }
    return 0;
}
static DWORD WINAPI closer(void *u) {
    set_windows_stack();
    for (int turn = 0; turn < 3000; turn++) {
        SYS(3, contested, 0, 0, 0, 0, 0);
        long long fd = SYS(257, -100, marked_name[turn % MARKED], 0, 0, 0, 0);
        if (fd < 0) InterlockedIncrement(&lost); else contested = fd;
        InterlockedIncrement(&closes);
    }
    return 0;
}

/* Helpers for what two threads do at once. */
static int big_ends[2]; static volatile long drained;
static DWORD WINAPI drain(void *u) {
    set_windows_stack(); Sleep(200);
    static char b[4096]; long long n;
    while (drained < 300000 && (n = SYS(0, big_ends[0], b, sizeof b, 0, 0, 0)) > 0) drained += (long)n;
    return 0;
}
static long long shared_file; static volatile long wrong_reads;
static DWORD WINAPI read_at(void *which) {
    set_windows_stack();
    int k = (int)(long long)which;
    for (int i = 0; i < 20000; i++) {
        unsigned v = 0; long long at = (i * 7 + k * 1000) % 65536;
        if (SYS(17, shared_file, &v, 4, at * 4, 0, 0) != 4 || v != at) InterlockedIncrement(&wrong_reads);
    }
    return 0;
}
static int port_now; static volatile long served;
static DWORD WINAPI client(void *u) {
    set_windows_stack();
    unsigned char a[16] = {2, 0, port_now >> 8, port_now & 255, 127, 0, 0, 1};
    long long s = SYS(41, 2, 1 | 0x80000, 0, 0, 0, 0); char b[16];
    if (SYS(42, s, a, 16, 0, 0, 0) == 0 && SYS(44, s, "ping", 4, 0x4000, 0, 0) == 4 && SYS(45, s, b, 16, 0, 0, 0) == 4 && !memcmp(b, "pong", 4)) served = 1;
    SYS(3, s, 0, 0, 0, 0, 0);
    return 0;
}
static int __stdcall mixed(double a, int b, double c, long long d, int e) { return a == 1.5 && b == 7 && c == -2.25 && d == 1LL << 40 && e == 5; }

static void enter_prestart(void);
/* The size of the main stack that the start finds in the header of this image, as `coil exe` writes it. */
static uint64_t stack_wanted = 64ull << 20;
#include "faults.h"
#include "rest.h"
#include "fuzz.h"
static int old_wanted; static char **child_words; static unsigned fuzz_count; static uint64_t fuzz_seed;
/* The pack. `harness pack DIR` writes a pack of the folder DIR\external and, beside it, what a step leaves on the disk:
   then every call below goes through a process that was given the pack. */
static const char *pack_dir;

static void disk_file(const char *name, const char *text) {
    char path[600];
    snprintf(path, sizeof path, "%s\\%s", pack_dir, name);
    for (char *p = path + strlen(pack_dir) + 1; *p; p++)
        if (*p == '\\') { *p = 0; CreateDirectoryA(path, 0); *p = '\\'; }
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL cannot write %s\n", path); ExitProcess(8); }
    fputs(text, f); fclose(f);
}

static void make_pack(void) {
    /* name, is a folder, first child or (for a file) its text, number of children */
    static const struct { const char *name; int folder, first, count; const char *text; } all[] = {
        {"", 1, 1, 1}, {"a", 1, 2, 4},
        {".hidden", 0, 0, 0, "h"}, {"Lib.antt", 0, 0, 0, "packed text"}, {"b", 1, 6, 1}, {"empty", 0, 0, 0, ""},
        {"C.oantt", 0, 0, 0, "0123456789"},
    };
    enum { N = sizeof all / sizeof all[0] };
    static unsigned char out[1024];
    uint64_t names = 32 + 32 * N, at = names;
    uint32_t name_at[N];
    for (int i = 0; i < N; i++) { name_at[i] = (uint32_t)at; memcpy(out + at, all[i].name, strlen(all[i].name)); at += strlen(all[i].name); }
    for (int i = 0; i < N; i++) {
        uint32_t length = (uint32_t)strlen(all[i].name);
        uint64_t kind = all[i].folder, first = all[i].first, count = all[i].count;
        if (!all[i].folder) { at = (at + 7) & ~7ull; first = at; count = strlen(all[i].text); memcpy(out + at, all[i].text, count); at += count; }
        unsigned char *e = out + 32 + 32 * i;
        memcpy(e, &name_at[i], 4); memcpy(e + 4, &length, 4); memcpy(e + 8, &kind, 8); memcpy(e + 16, &first, 8); memcpy(e + 24, &count, 8);
    }
    uint64_t n = N;
    memcpy(out, "RTPACK1", 8); memcpy(out + 8, &n, 8); memcpy(out + 16, &names, 8); memcpy(out + 24, &at, 8);
    char path[600];
    CreateDirectoryA(pack_dir, 0);
    snprintf(path, sizeof path, "%s\\pack.bin", pack_dir);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("FAIL cannot write %s\n", path); ExitProcess(8); }
    fwrite(out, 1, at, f); fclose(f);
    /* what a step wrote, and one file of a name that the pack has */
    disk_file("external\\a\\written\\w.txt", "written");
    disk_file("external\\a\\Lib.antt", "what the disk says");
    disk_file("external\\a\\b\\new.txt", "new");
    wchar_t wide[600];
    MultiByteToWideChar(65001, 0, path, -1, wide, 600);
    SetEnvironmentVariableW(L"RATTLE_PACK", wide);
    snprintf(path, sizeof path, "%s\\external", pack_dir);
    MultiByteToWideChar(65001, 0, path, -1, wide, 600);
    SetEnvironmentVariableW(L"RATTLE_PACK_ROOT", wide);
}

/* The names of the folder, sorted, each with `/` after a folder, joined by spaces; `.` and `..` left out. */
static void listing(const char *path, char *out, size_t size, long long chunk) {
    static char found[64][300];
    int count = 0;
    char d[4096];
    long long dir = SYS(257, -100, path, 0x10000, 0, 0, 0), n;
    out[0] = 0;
    if (dir < 0) { snprintf(out, size, "open %lld", dir); return; }
    while ((n = SYS(217, dir, d, chunk, 0, 0, 0)) > 0)
        for (long long at = 0; at < n; at += *(unsigned short *)(d + at + 16)) {
            const char *name = d + at + 19;
            if (strcmp(name, ".") && strcmp(name, "..") && count < 64)
                snprintf(found[count++], 300, "%s%s", name, d[at + 18] == 4 ? "/" : "");
        }
    if (n < 0) snprintf(out, size, "read %lld", n);
    SYS(3, dir, 0, 0, 0, 0, 0);
    qsort(found, count, 300, (int (*)(const void *, const void *))strcmp);
    for (int i = 0; i < count; i++) { strncat(out, i ? " " : "", size - strlen(out) - 1); strncat(out, found[i], size - strlen(out) - 1); }
}

static int pack_tests(void) {
    make_pack();
    char root[600], path[700], text[64] = {0}, st[144];
    snprintf(root, sizeof root, "%s/external", pack_dir);
    for (char *p = root; *p; p++) if (*p == '\\') *p = '/';
#define BELOW(name) (snprintf(path, sizeof path, "%s/%s", root, name), path)

    long long fd = SYS(257, -100, BELOW("a/Lib.antt"), 0, 0, 0, 0);
    long long n = SYS(0, fd, text, sizeof text, 0, 0, 0);
    CHECK(fd >= 3 && n == 11 && !memcmp(text, "packed text", 11), "pack: the pack's bytes, not the disk's (%lld, %lld)", fd, n);
    CHECK(SYS(0, fd, text, sizeof text, 0, 0, 0) == 0, "pack: then the end");
    CHECK(SYS(8, fd, 0, 2, 0, 0, 0) == 11 && SYS(8, fd, 7, 0, 0, 0, 0) == 7, "pack: lseek");
    n = SYS(0, fd, text, sizeof text, 0, 0, 0);
    CHECK(n == 4 && !memcmp(text, "text", 4), "pack: read after lseek");
    n = SYS(17, fd, text, 4, 7, 0, 0);
    CHECK(n == 4 && !memcmp(text, "text", 4) && SYS(17, fd, text, 4, 99, 0, 0) == 0, "pack: pread");
    CHECK(SYS(1, fd, "x", 1, 0, 0, 0) < 0, "pack: no write through a descriptor");
    CHECK(SYS(5, fd, st, 0, 0, 0, 0) == 0 && *(long long *)(st + 48) == 11 && (*(unsigned *)(st + 24) & 0170000) == 0100000
          && *(uint64_t *)st == 0x5041434b, "pack: fstat");
    unsigned long long number = *(uint64_t *)(st + 8);
    CHECK(SYS(262, -100, path, st, 0, 0, 0) == 0 && *(long long *)(st + 48) == 11 && *(uint64_t *)(st + 8) == number,
          "pack: stat names the same file");
    CHECK(SYS(3, fd, 0, 0, 0, 0, 0) == 0, "pack: close");
    CHECK(SYS(262, -100, BELOW("a/b/C.oantt"), st, 0, 0, 0) == 0 && *(long long *)(st + 48) == 10 && *(uint64_t *)(st + 8) != number,
          "pack: another file has another number");
    CHECK(SYS(262, -100, BELOW("a/b"), st, 0, 0, 0) == 0 && (*(unsigned *)(st + 24) & 0170000) == 0040000, "pack: stat of a folder");

    /* names that no file of the disk has in any case: the pack alone could answer them, and doesn't */
    static const char *wrong[] = {"a/b/c.oantt", "a/.HIDDEN", "a/Empty.", "a/empty ", "a/b/C.oantt/x", "a/none"};
    for (int i = 0; i < 6; i++) {
        long long r = SYS(257, -100, BELOW(wrong[i]), 0, 0, 0, 0);
        if (i < 2) CHECK(r != 0 && SYS(262, -100, path, st, 0, 0, 0) == 0 ? *(uint64_t *)st != 0x5041434b : 1,
                         "pack: %s is not of the pack (%lld)", wrong[i], r);
        else CHECK(r < 0, "pack: %s is not found (%lld)", wrong[i], r);
        if (r >= 0) SYS(3, r, 0, 0, 0, 0, 0);
    }

    CHECK(SYS(257, -100, BELOW("a/Lib.antt"), 0x241, 0644, 0, 0) == -30, "pack: no truncating open");
    CHECK(SYS(257, -100, path, 1, 0, 0, 0) == -30 && SYS(257, -100, path, 2, 0, 0, 0) == -30, "pack: no open for writing");
    CHECK(SYS(257, -100, path, 0xc1, 0644, 0, 0) == -17, "pack: a file that is there is not made");
    CHECK(SYS(21, path, 4, 0, 0, 0, 0) == 0 && SYS(21, path, 2, 0, 0, 0, 0) == -30, "pack: access");

    char all[2000];
    listing(BELOW("a"), all, sizeof all, 4096);
    CHECK(!strcmp(all, ".hidden Lib.antt b/ empty written/"), "pack: a listing has each name once: %s", all);
    listing(path, all, sizeof all, 40);
    CHECK(!strcmp(all, ".hidden Lib.antt b/ empty written/"), "pack: the same, a name at a time: %s", all);
    listing(BELOW("a/b"), all, sizeof all, 4096);
    CHECK(!strcmp(all, "C.oantt new.txt"), "pack: pack and disk in one folder: %s", all);
    listing(BELOW("a/written"), all, sizeof all, 4096);
    CHECK(!strcmp(all, "w.txt"), "pack: a folder of the disk alone: %s", all);

    long long folder = SYS(257, -100, BELOW("a"), 0x10000, 0, 0, 0);
    fd = SYS(257, folder, "b/C.oantt", 0, 0, 0, 0);
    n = SYS(0, fd, text, sizeof text, 0, 0, 0);
    CHECK(folder >= 3 && n == 10 && !memcmp(text, "0123456789", 10), "pack: openat below a folder of the pack");
    CHECK(SYS(262, folder, "Lib.antt", st, 0, 0, 0) == 0 && *(long long *)(st + 48) == 11, "pack: fstatat below a folder");
    SYS(3, fd, 0, 0, 0, 0, 0); SYS(3, folder, 0, 0, 0, 0, 0);

    fd = SYS(257, -100, BELOW("a/written/out.txt"), 0x241, 0644, 0, 0);
    n = SYS(1, fd, "made", 4, 0, 0, 0);
    SYS(3, fd, 0, 0, 0, 0, 0);
    fd = SYS(257, -100, path, 0, 0, 0, 0);
    CHECK(n == 4 && SYS(0, fd, text, sizeof text, 0, 0, 0) == 4 && !memcmp(text, "made", 4), "pack: what is written is read back");
    SYS(3, fd, 0, 0, 0, 0, 0);
    /* a folder that the disk has and doesn't give: the pack's names alone would be a wrong answer */
    {
        wchar_t wide[600];
        snprintf(path, sizeof path, "%s\\external\\a\\b", pack_dir);
        MultiByteToWideChar(65001, 0, path, -1, wide, 600);
        HANDLE held = CreateFileW(wide, GENERIC_READ, 0, 0, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, 0);
        fd = SYS(257, -100, BELOW("a/b"), 0x10000, 0, 0, 0);
        CHECK(held != INVALID_HANDLE_VALUE && fd < 0, "pack: a folder that the disk holds back is not listed by the pack alone (%lld)", fd);
        if (fd >= 0) SYS(3, fd, 0, 0, 0, 0, 0);
        CloseHandle(held);
    }
    /* The pack is read only: what would change one of its files or names says so, and it is read as before. */
    {
        fd = SYS(257, -100, BELOW("a/written/new"), 0x241, 0644, 0, 0);
        SYS(1, fd, "new", 3, 0, 0, 0);
        SYS(3, fd, 0, 0, 0, 0, 0);
        char from[700];
        strcpy(from, path);
        long long removed = SYS(87, BELOW("a/Lib.antt"), 0, 0, 0, 0, 0), over = SYS(82, from, path, 0, 0, 0, 0);
        long long away = SYS(82, path, from, 0, 0, 0, 0);
        CHECK(removed == -30 && over == -30 && away == -30, "pack: no remove, no rename over or away (%lld, %lld, %lld)", removed, over, away);
        fd = SYS(257, -100, path, 0, 0, 0, 0);
        long long copy = SYS(32, fd, 0, 0, 0, 0, 0);
        n = SYS(0, copy, text, 6, 0, 0, 0);
        CHECK(copy >= 3 && n == 6 && !memcmp(text, "packed", 6) && SYS(3, fd, 0, 0, 0, 0, 0) == 0 && SYS(0, copy, text, 5, 0, 0, 0) == 5,
              "pack: and a descriptor of one can be copied (%lld)", copy);
        SYS(3, copy, 0, 0, 0, 0, 0);
    }
#undef BELOW
    printf("%s: %d failures\n", "pack", failures);
    return failures;
}
static DWORD WINAPI tests(void *unused) {
    AddVectoredExceptionHandler(1, on_fault);
    make_iat();
    disp = VirtualAlloc(0, sizeof DISPATCH, MEM_COMMIT|MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(disp, DISPATCH, sizeof DISPATCH);
    set_windows_stack();
    if (fuzz_count) ExitProcess(fuzz(fuzz_seed, fuzz_count));
    if (pack_dir) ExitProcess(pack_tests());
    if (child_words) ExitProcess(child_case(child_words[0], child_words[1]));

    /* Letters typed at a console, read in pieces that cut them. */
    if (!GetConsoleWindow() && !AllocConsole()) printf("no console\n");
    HANDLE keys = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, 3, 0, 3, 0, 0);
    SetStdHandle(STD_INPUT_HANDLE, keys);
    { const wchar_t *t = L"\x0103\x0219z\r"; INPUT_RECORD in[8] = {0}; DWORD put = 0;
      for (int i = 0; i < 8; i++) { in[i].EventType = KEY_EVENT; in[i].Event.KeyEvent.bKeyDown = !(i & 1); in[i].Event.KeyEvent.wRepeatCount = 1; in[i].Event.KeyEvent.uChar.UnicodeChar = t[i / 2]; if (t[i / 2] == 13) in[i].Event.KeyEvent.wVirtualKeyCode = VK_RETURN; }
      if (keys != INVALID_HANDLE_VALUE && WriteConsoleInputW(keys, in, 8, &put) && put == 8) {
        char typed[16] = {0}; long long n = SYS(0, 0, typed, 3, 0, 0, 0), m = SYS(0, 0, typed + 3, 9, 0, 0, 0);
        CHECK(n == 3 && m == 4 && !memcmp(typed, "\xc4\x83\xc8\x99z\r\n", 7), "letters typed at a console: %lld + %lld bytes", n, m);
      } else printf("no console input: %lu\n", GetLastError()); }

    long long r = SYS(9, 0, 1 << 20, 3, 0x22, -1, 0);
    CHECK(r > 0 && (r & 0xfff) == 0, "mmap 1 MiB -> %llx", r);
    printf("(madvise next)\n"); fflush(stdout);
    char *m = (char*)r; m[0] = 7; m[(1 << 20) - 1] = 9;
    CHECK(SYS(28, m, 1 << 20, 4, 0, 0, 0) == 0 && m[0] == 0 && m[(1 << 20) - 1] == 0, "madvise DONTNEED zeroes");
    m[5] = 1;
    CHECK(SYS(11, m, 1 << 20, 0, 0, 0, 0) == 0, "munmap");
    MEMORY_BASIC_INFORMATION mbi; VirtualQuery(m, &mbi, sizeof mbi);
    CHECK(mbi.State != MEM_COMMIT, "munmap decommitted (state %lx)", mbi.State);
    CHECK(mbi.State == MEM_FREE, "munmap of a whole mapping gives its addresses back");
    r = SYS(9, 0, 1 << 20, 3, 0x22, -1, 0); m = (char*)r;
    SYS(11, m, 1 << 19, 0, 0, 0, 0); m[1 << 19] = 5; VirtualQuery(m, &mbi, sizeof mbi);
    CHECK(mbi.State == MEM_RESERVE && m[1 << 19] == 5, "munmap of the first half keeps the second");
    SYS(11, m + (1 << 19), 1 << 19, 0, 0, 0, 0);
    CHECK(SYS(25, 0, 0, 0, 0, 0, 0) == -12, "mremap refused");
    long long nul = SYS(257, -100, "/dev/null", 0, 0, 0, 0);
    CHECK(nul >= 3 && SYS(0, nul, m, 4, 0, 0, 0) == 0 && SYS(8, nul, 0, 0, 0, 0, 0) == 0 && SYS(1, nul, "a", 1, 0, 0, 0) == -9, "/dev/null");
    SYS(3, nul, 0, 0, 0, 0, 0);

    long long ts[2] = {0, 0};
    CHECK(SYS(228, 0, ts, 0, 0, 0, 0) == 0 && ts[0] > 1700000000 && ts[1] >= 0 && ts[1] < 1000000000, "clock REALTIME %lld.%09lld", ts[0], ts[1]);
    long long t1[2], t2[2];
    SYS(228, 1, t1, 0, 0, 0, 0);
    long long req[2] = {0, 20000000};
    CHECK(SYS(35, req, 0, 0, 0, 0, 0) == 0, "nanosleep 20 ms");
    SYS(228, 1, t2, 0, 0, 0, 0);
    long long ns = (t2[0] - t1[0]) * 1000000000 + (t2[1] - t1[1]);
    CHECK(ns >= 15000000 && ns < 500000000, "clock MONOTONIC advanced %lld ns", ns);

    unsigned char info[112]; memset(info, 0xff, sizeof info);
    CHECK(SYS(99, info, 0, 0, 0, 0, 0) == 0 && *(uint64_t*)(info + 32) > (64ull << 20), "sysinfo total %llu MiB", *(uint64_t*)(info + 32) >> 20);
    uint64_t lim[2];
    CHECK(SYS(97, 3, lim, 0, 0, 0, 0) == 0, "getrlimit %llu", lim[0]);
    CHECK(SYS(14, 3, info, 0, 8, 0, 0) == -22, "rt_sigprocmask probe gives EINVAL");
    CHECK(SYS(13, 13, 0, 0, 8, 0, 0) == 0, "rt_sigaction ignored");
    CHECK(SYS(1, 1, "write: hello\n", 13, 0, 0, 0) == 13, "write to stdout");
    struct { const char *b; long long n; } iov[2] = {{"writev: ", 8}, {"two parts\n", 10}};
    CHECK(SYS(20, 2, iov, 2, 0, 0, 0) == 18, "writev to stderr");
    CHECK(SYS(1, 7, "x", 1, 0, 0, 0) == -9, "bad descriptor");
    CHECK(SYS(24, 0, 0, 0, 0, 0, 0) == 0, "sched_yield");
    unsigned char rnd[32] = {0};
    CHECK(SYS(318, rnd, 32, 0, 0, 0, 0) == 32, "getrandom 32 bytes (%02x%02x%02x%02x)", rnd[0], rnd[1], rnd[2], rnd[3]);
    CHECK(SYS(999, 0, 0, 0, 0, 0, 0) == -38, "unknown call gives ENOSYS");

    volatile LONG word = 5;
    CHECK(SYS(202, &word, 0 | 128, 4, 0, 0, 0) == 0, "futex wait returns at once if the value differs");
    long long timeout[2] = {0, 50000000};
    SYS(228, 1, t1, 0, 0, 0, 0);
    r = SYS(202, &word, 0 | 128, 5, timeout, 0, 0);
    SYS(228, 1, t2, 0, 0, 0, 0);
    ns = (t2[0] - t1[0]) * 1000000000 + (t2[1] - t1[1]);
    CHECK(r == -110 && ns >= 40000000, "futex wait times out (%lld, %lld ms)", r, ns / 1000000);

    /* Files, through emu.c. */
    char cwd[512];
    r = SYS(79, cwd, sizeof cwd, 0, 0, 0, 0);
    CHECK(r > 0 && cwd[0] == '/', "getcwd -> %s", cwd);
    SYS(84, "rt-dir/sub", 0, 0, 0, 0, 0); SYS(87, "rt-dir/a.txt", 0, 0, 0, 0, 0); SYS(87, "rt-dir/b.txt", 0, 0, 0, 0, 0); SYS(84, "rt-dir", 0, 0, 0, 0, 0);
    CHECK(SYS(83, "rt-dir", 0755, 0, 0, 0, 0) == 0, "mkdir");
    CHECK(SYS(83, "rt-dir", 0755, 0, 0, 0, 0) == -17, "mkdir again gives EEXIST");
    long long fd = SYS(257, -100, "rt-dir/a.txt", 0x41 | 0x200, 0644, 0, 0);   /* O_WRONLY|O_CREAT|O_TRUNC */
    CHECK(fd >= 3, "openat create -> fd %lld", fd);
    CHECK(SYS(1, fd, "hello, file\n", 12, 0, 0, 0) == 12, "write to the file");
    CHECK(SYS(18, fd, "HELLO", 5, 0, 0, 0) == 5, "pwrite at 0");
    CHECK(SYS(8, fd, 0, 1, 0, 0, 0) == 12, "lseek SEEK_CUR stays at 12 after pwrite");
    CHECK(SYS(3, fd, 0, 0, 0, 0, 0) == 0, "close");
    CHECK(SYS(3, fd, 0, 0, 0, 0, 0) == -9, "close again gives EBADF");
    fd = SYS(257, 0xffffff9cLL, "rt-dir/a.txt", 0, 0, 0, 0);
    char buf[64] = {0};
    CHECK(SYS(0, fd, buf, 64, 0, 0, 0) == 12 && memcmp(buf, "HELLO, file\n", 12) == 0, "read back: %.11s", buf);
    CHECK(SYS(0, fd, buf, 64, 0, 0, 0) == 0, "read at the end gives 0");
    unsigned char stx[256];
    CHECK(SYS(5, fd, stx, 0, 0, 0, 0) == 0 && *(uint64_t*)(stx + 48) == 12 && (*(uint32_t*)(stx + 24) & 0170000) == 0100000, "fstat: regular file of 12 bytes");
    CHECK(SYS(332, 0xffffff9cLL, "rt-dir", 0, 0x7ff, stx, 0) == 0 && (*(uint16_t*)(stx + 28) & 0170000) == 0040000, "statx: a directory");
    CHECK(SYS(332, -100, "rt-dir/none", 0, 0x7ff, stx, 0) == -2, "statx of a missing file gives ENOENT");
    SYS(3, fd, 0, 0, 0, 0, 0);
    CHECK(SYS(82, "rt-dir/a.txt", "rt-dir/b.txt", 0, 0, 0, 0) == 0, "rename");
    CHECK(SYS(83, "rt-dir/sub", 0755, 0, 0, 0, 0) == 0, "mkdir sub");
    long long dfd = SYS(257, -100, "rt-dir", 0x10000, 0, 0, 0);
    CHECK(dfd >= 3, "open the directory -> fd %lld", dfd);
    unsigned char dents[4096]; int names = 0, found_b = 0, found_sub = 0;
    for (;;) {
        long long n = SYS(217, dfd, dents, sizeof dents, 0, 0, 0);
        if (n <= 0) break;
        for (long long at = 0; at < n; at += *(uint16_t*)(dents + at + 16)) {
            const char *name = (const char*)dents + at + 19; names++;
            if (!strcmp(name, "b.txt") && dents[at + 18] == 8) found_b = 1;
            if (!strcmp(name, "sub") && dents[at + 18] == 4) found_sub = 1;
        }
    }
    CHECK(names == 4 && found_b && found_sub, "getdents64: . .. b.txt sub (%d names)", names);
    long long f2 = SYS(257, dfd, "b.txt", 0, 0, 0, 0);
    CHECK(f2 >= 3 && SYS(0, f2, buf, 5, 0, 0, 0) == 5, "openat relative to a directory fd");
    SYS(3, f2, 0, 0, 0, 0, 0);
    CHECK(SYS(263, dfd, "sub", 0x200, 0, 0, 0) == 0, "unlinkat AT_REMOVEDIR");
    CHECK(SYS(263, dfd, "b.txt", 0, 0, 0, 0) == 0, "unlinkat a file");
    SYS(3, dfd, 0, 0, 0, 0, 0);
    CHECK(SYS(84, "rt-dir", 0, 0, 0, 0, 0) == 0, "rmdir");
    /* ---- a rename over a file that somebody holds open: what writes a file beside its place and renames it ---- */
    {
        char text[16];
        CHECK(SYS(83, "rn", 0755, 0, 0, 0, 0) == 0, "mkdir rn");
#define PUT(path, content) do { long long w = SYS(2, path, 0x241, 0644, 0, 0, 0); SYS(1, w, content, strlen(content), 0, 0, 0); SYS(3, w, 0, 0, 0, 0, 0); } while (0)
#define SAYS(at, want) (memset(text, 0, 16), SYS(0, at, text, 15, 0, 0, 0) == (long long)strlen(want) && !strcmp(text, want))
        PUT("rn/out", "old");
        long long reader = SYS(2, "rn/out", 0, 0, 0, 0, 0);
        PUT("rn/out.partial", "new!");
        long long r = SYS(82, "rn/out.partial", "rn/out", 0, 0, 0, 0);
        CHECK(r == 0, "rename over a file that is open for reading -> %lld", r);
        CHECK(SAYS(reader, "old"), "who had it open reads the old content: %s", text);
        SYS(3, reader, 0, 0, 0, 0, 0);
        long long after = SYS(2, "rn/out", 0, 0, 0, 0, 0);
        CHECK(SAYS(after, "new!"), "the name has the new content: %s", text);
        SYS(3, after, 0, 0, 0, 0, 0);
        CHECK(SYS(4, "rn/out.partial", stx, 0, 0, 0, 0) == -2, "the old name is gone");

        PUT("rn/out.partial", "newer");
        HANDLE strict = CreateFileA("rn/out", GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
        r = SYS(82, "rn/out.partial", "rn/out", 0, 0, 0, 0);
        CHECK(strict != INVALID_HANDLE_VALUE && r == -13, "over a file that another program holds against it: refused, %lld", r);
        CloseHandle(strict);
        after = SYS(2, "rn/out", 0, 0, 0, 0, 0);
        CHECK(SAYS(after, "new!"), "and it keeps its content: %s", text);
        SYS(3, after, 0, 0, 0, 0, 0);
        r = SYS(82, "rn/out.partial", "rn/out", 0, 0, 0, 0);
        CHECK(r == 0, "once that program closed it -> %lld", r);

        CHECK(SYS(83, "rn/dir", 0755, 0, 0, 0, 0) == 0, "mkdir rn/dir");
        PUT("rn/file", "x");
        r = SYS(82, "rn/file", "rn/dir", 0, 0, 0, 0);
        CHECK(r < 0, "a file over a folder is refused: %lld", r);
        r = SYS(316, -100, "rn/file", -100, "rn/out", 1, 0);
        CHECK(r == -17, "RENAME_NOREPLACE over a file: %lld", r);
        SYS(87, "rn/file", 0, 0, 0, 0, 0); SYS(87, "rn/out", 0, 0, 0, 0, 0);
        CHECK(SYS(84, "rn/dir", 0, 0, 0, 0, 0) == 0 && SYS(84, "rn", 0, 0, 0, 0, 0) == 0, "rn is empty and goes");
#undef PUT
#undef SAYS
    }
    /* ---- the rules of paths, links and devices ---- */
    {
        SYS(83, "rl", 0755, 0, 0, 0, 0); SYS(83, "rl/in", 0755, 0, 0, 0, 0);
        long long w = SYS(257, -100, "rl/in/plain", 0x41 | 0x200, 0644, 0, 0); SYS(1, w, "plain", 5, 0, 0, 0); SYS(3, w, 0, 0, 0, 0, 0);
        unsigned char stx[256], st[144];
#define TELL(what, call) { long long got = (call); printf("said %s: %lld\n", what, got); fflush(stdout); if (got >= 3) SYS(3, got, 0, 0, 0, 0, 0); }
#define OPEN(path, flags) SYS(257, -100, path, flags, 0, 0, 0)
        TELL(".. behind a backslash", OPEN("rl\\..\\rl/in/plain", 0));
        TELL(".. before a backslash", OPEN("..\\x", 0));
        TELL(".. between slashes", OPEN("rl/in/../in/plain", 0));
        TELL("a colon", OPEN("rl/in/plain:stream", 0));
        TELL("a colon, stat", SYS(4, "rl/in/plain:stream", st, 0, 0, 0, 0));
        TELL("//host/share", OPEN("//nosuchhost/share/x", 0));
        TELL("CON", OPEN("CON", 0));
        TELL("NUL", OPEN("NUL", 0));
        TELL("COM1", OPEN("COM1", 0));
        TELL("conin$", OPEN("CONIN$", 0));
        TELL("folder/CON", OPEN("rl/in/CON", 0));
        TELL("folder/NUL", OPEN("rl/in/NUL", 0));
        TELL("folder/nul.txt", OPEN("rl/in/nul.txt", 0));
        TELL("a missing file", OPEN("rl/in/none", 0));
        TELL("a missing folder", OPEN("rl/none/none", 0));
        TELL("a file as a folder", OPEN("rl/in/plain/x", 0));
        TELL("a folder for reading", OPEN("rl/in", 0));
        TELL("a folder for writing", OPEN("rl/in", 1));
        TELL("O_DIRECTORY of a file", OPEN("rl/in/plain", 0x10000));
        TELL("O_DIRECTORY of nothing", OPEN("rl/in/none", 0x10000));
        TELL("a name that ends in a slash", OPEN("rl/in/plain/", 0));
        TELL("a star", OPEN("rl/in/pl*", 0));
        TELL("an empty path", OPEN("", 0));
        long long dir = OPEN("rl/in", 0);
        unsigned char d[2048];
        long long listed = SYS(217, dir, d, sizeof d, 0, 0, 0);
        printf("said a folder that was opened plainly lists: %lld\n", listed > 0 ? 1 : listed);
        printf("said it is a folder: %lld %o\n", SYS(5, dir, st, 0, 0, 0, 0), *(uint32_t*)(st + 24) & 0170000);
        TELL("openat below it", SYS(257, dir, "plain", 0, 0, 0, 0));
        TELL("openat below a file", SYS(257, OPEN("rl/in/plain", 0), "x", 0, 0, 0, 0));
        TELL("openat below no descriptor", SYS(257, 999, "x", 0, 0, 0, 0));
        SYS(3, dir, 0, 0, 0, 0, 0);
        /* links: a file's, a folder's, one that leads nowhere */
        int linked = CreateSymbolicLinkW(L"rl\\link", L"in\\plain", 2) && CreateSymbolicLinkW(L"rl\\to-in", L"in", 3)
                     && CreateSymbolicLinkW(L"rl\\dangling", L"none", 2);
        printf("said links could be made: %d\n", linked);
        if (linked) {
            TELL("a link, followed", OPEN("rl/link", 0));
            TELL("a link with O_NOFOLLOW", OPEN("rl/link", 0x20000));
            TELL("a plain file with O_NOFOLLOW", OPEN("rl/in/plain", 0x20000));
            TELL("a link with O_NOFOLLOW and O_TRUNC", OPEN("rl/link", 0x20000 | 0x200 | 1));
            TELL("a folder's link with O_NOFOLLOW", OPEN("rl/to-in", 0x20000));
            TELL("through a folder's link with O_NOFOLLOW", OPEN("rl/to-in/plain", 0x20000));
            TELL("a dangling link", OPEN("rl/dangling", 0));
            TELL("a dangling link with O_NOFOLLOW", OPEN("rl/dangling", 0x20000));
            printf("said the link's target is whole: %lld %llu\n", SYS(4, "rl/in/plain", st, 0, 0, 0, 0), *(uint64_t*)(st + 48));
            printf("said stat of a link: %lld %o\n", SYS(4, "rl/link", st, 0, 0, 0, 0), *(uint32_t*)(st + 24) & 0170000);
            printf("said lstat of a link: %lld %o\n", SYS(6, "rl/link", st, 0, 0, 0, 0), *(uint32_t*)(st + 24) & 0170000);
            printf("said statx of a link, not followed: %lld %o\n", SYS(332, -100, "rl/link", 0x100, 0x7ff, stx, 0), *(uint16_t*)(stx + 28) & 0170000);
            printf("said newfstatat of a folder's link: %lld %o\n", SYS(262, -100, "rl/to-in", st, 0, 0, 0), *(uint32_t*)(st + 24) & 0170000);
            TELL("stat of a dangling link", SYS(4, "rl/dangling", st, 0, 0, 0, 0));
            TELL("lstat of a dangling link", SYS(6, "rl/dangling", st, 0, 0, 0, 0));
            DeleteFileW(L"rl\\link"); RemoveDirectoryW(L"rl\\to-in"); DeleteFileW(L"rl\\dangling");
        }
        SYS(87, "rl/in/plain", 0, 0, 0, 0, 0); SYS(87, "rl/in/nul.txt", 0, 0, 0, 0, 0); SYS(84, "rl/in", 0, 0, 0, 0, 0); SYS(84, "rl", 0, 0, 0, 0, 0);
    }
    /* ---- many threads on files ---- */
    {
        static unsigned content[WORDS];
        for (int f = 0; f < MARKED; f++) {
            snprintf(marked_name[f], 32, "rt-marked-%d", f);
            for (unsigned i = 0; i < WORDS; i++) content[i] = (unsigned)f << 24 | i;
            long long w = SYS(257, -100, marked_name[f], 0x41 | 0x200, 0644, 0, 0); SYS(1, w, content, sizeof content, 0, 0, 0); SYS(3, w, 0, 0, 0, 0, 0);
        }
        HANDLE many[12];
        for (long long i = 0; i < 12; i++) many[i] = CreateThread(0, 1 << 20, loader, (void *)i, 0, 0);
        WaitForMultipleObjects(12, many, 1, INFINITE);
        CHECK(torn == 0 && lost == 0, "12 threads open, read, stat and close 3,600 times (%ld torn, %ld lost)", torn, lost);
        torn = lost = 0;
        original = SYS(257, -100, marked_name[3], 0, 0, 0, 0); duplicate = SYS(32, original, 0, 0, 0, 0, 0);
        stop_reading = 0;
        HANDLE beside = CreateThread(0, 1 << 20, at_offsets, 0, 0, 0);
        unsigned block[64]; long wrong = 0;
        for (int round = 0; round < 40; round++) {
            SYS(8, duplicate, 0, 0, 0, 0, 0);
            unsigned expect = 0; long long n;
            while ((n = SYS(0, duplicate, block, sizeof block, 0, 0, 0)) > 0) {
                if (!one_piece(block, n) || (block[0] & 0xffffff) != expect) wrong++;
                expect = (block[0] & 0xffffff) + (unsigned)(n / 4);
            }
            if (expect != WORDS) wrong++;
        }
        stop_reading = 1; WaitForSingleObject(beside, INFINITE);
        CHECK(wrong == 0 && torn == 0, "reads on through a duplicate beside reads at offsets (%ld wrong, %ld torn)", wrong, torn);
        SYS(3, original, 0, 0, 0, 0, 0); SYS(3, duplicate, 0, 0, 0, 0, 0);
        torn = lost = 0; stop_reading = 0;
        contested = SYS(257, -100, marked_name[0], 0, 0, 0, 0);
        HANDLE readers[4];
        for (int i = 0; i < 4; i++) readers[i] = CreateThread(0, 1 << 20, reader_of_contested, 0, 0, 0);
        HANDLE c = CreateThread(0, 1 << 20, closer, 0, 0, 0);
        WaitForSingleObject(c, INFINITE); stop_reading = 1; WaitForMultipleObjects(4, readers, 1, INFINITE);
        CHECK(torn == 0 && lost == 0 && closes == 3000 && raced_reads > 0, "reads beside 3,000 closes and opens (%ld reads, %ld torn, %ld lost)", raced_reads, torn, lost);
        SYS(3, contested, 0, 0, 0, 0, 0);
        for (int f = 0; f < MARKED; f++) SYS(87, marked_name[f], 0, 0, 0, 0, 0);
    }
    int ends[2];
    CHECK(SYS(293, ends, 0, 0, 0, 0, 0) == 0, "pipe2 -> %d %d", ends[0], ends[1]);
    CHECK(SYS(1, ends[1], "through", 7, 0, 0, 0) == 7 && SYS(0, ends[0], buf, 64, 0, 0, 0) == 7, "a pipe carries bytes");
    long long d = SYS(32, ends[1], 0, 0, 0, 0, 0);
    CHECK(d >= 3, "dup -> %lld", d);
    SYS(3, d, 0, 0, 0, 0, 0); SYS(3, ends[0], 0, 0, 0, 0, 0); SYS(3, ends[1], 0, 0, 0, 0, 0);
    unsigned char mask[128];
    CHECK(SYS(204, 0, sizeof mask, mask, 0, 0, 0) == 8 && (mask[0] & 1), "sched_getaffinity");
    unsigned char uts[390];
    CHECK(SYS(63, uts, 0, 0, 0, 0, 0) == 0 && !strcmp((char*)uts, "Windows") && !strcmp((char*)uts + 260, "x86_64"), "uname: %s %s", uts, uts + 65);
    CHECK(SYS(16, 1, 0x5401, 0, 0, 0, 0) == 0 || SYS(16, 1, 0x5401, 0, 0, 0, 0) == -25, "ioctl TCGETS answers");

    /* A write to a full pipe waits for this program's other thread. */
    SYS(293, big_ends, 0, 0, 0, 0, 0);
    HANDLE dr = CreateThread(0, 1 << 20, drain, 0, 0, 0);
    static char much[300000];
    long long wrote = SYS(1, big_ends[1], much, sizeof much, 0, 0, 0);
    CHECK(wrote == 300000 && WaitForSingleObject(dr, 5000) == 0 && drained == 300000, "300,000 bytes through a pipe to another thread");
    CHECK(SYS(17, big_ends[0], buf, 4, 0, 0, 0) == -29, "pread of a pipe gives ESPIPE");
    /* Reads at an offset, from four threads, on one descriptor. */
    static unsigned numbers[65536]; for (unsigned i = 0; i < 65536; i++) numbers[i] = i;
    shared_file = SYS(257, -100, "rt-numbers", 0x42 | 0x200, 0644, 0, 0);
    SYS(1, shared_file, numbers, sizeof numbers, 0, 0, 0);
    HANDLE four[4]; for (long long i = 0; i < 4; i++) four[i] = CreateThread(0, 1 << 20, read_at, (void *)i, 0, 0);
    WaitForMultipleObjects(4, four, 1, INFINITE);
    CHECK(wrong_reads == 0, "80,000 reads at an offset from 4 threads (%ld wrong)", wrong_reads);
    long long when[4] = {1700000000, 0, 1600000000, 500000000};
    CHECK(SYS(280, shared_file, 0, when, 0, 0, 0) == 0 && SYS(5, shared_file, stx, 0, 0, 0, 0) == 0 && *(int64_t*)(stx + 88) == 1600000000 && *(int64_t*)(stx + 96) == 500000000, "futimens sets the time");
    CHECK(SYS(91, shared_file, 0444, 0, 0, 0, 0) == 0 && SYS(5, shared_file, stx, 0, 0, 0, 0) == 0 && (*(uint32_t*)(stx + 24) & 0777) == 0444, "fchmod makes it read-only");
    CHECK(SYS(90, "rt-numbers", 0644, 0, 0, 0, 0) == 0 && SYS(5, shared_file, stx, 0, 0, 0, 0) == 0 && (*(uint32_t*)(stx + 24) & 0777) == 0644, "chmod takes it back");
    SYS(3, shared_file, 0, 0, 0, 0, 0); SYS(87, "rt-numbers", 0, 0, 0, 0, 0);

    /* The files of names, and sockets. */
    static char text[65536];
    fd = SYS(257, -100, "/etc/resolv.conf", 0, 0, 0, 0);
    r = SYS(0, fd, text, sizeof text - 1, 0, 0, 0);
    CHECK(fd >= 3 && r >= 0 && SYS(3, fd, 0, 0, 0, 0, 0) == 0, "/etc/resolv.conf: %.40s", text);
    fd = SYS(257, -100, "/etc/hosts", 0, 0, 0, 0);
    r = SYS(0, fd, text, sizeof text - 1, 0, 0, 0); if (r > 0) text[r] = 0;
    CHECK(r > 0 && strstr(text, "127.0.0.1 localhost") && SYS(0, fd, text, 9, 0, 0, 0) == 0, "/etc/hosts");
    SYS(3, fd, 0, 0, 0, 0, 0);
    long long ls = SYS(41, 2, 1 | 0x80000, 0, 0, 0, 0);
    unsigned char sa[128] = {2, 0, 0, 0, 127, 0, 0, 1}; int sl = 16;
    CHECK(ls >= 3 && SYS(49, ls, sa, 16, 0, 0, 0) == 0 && SYS(50, ls, 5, 0, 0, 0, 0) == 0, "socket, bind, listen");
    CHECK(SYS(51, ls, sa, &sl, 0, 0, 0) == 0 && sl == 16 && (port_now = sa[2] << 8 | sa[3]) > 0, "getsockname: port %d", port_now);
    CreateThread(0, 1 << 20, client, 0, 0, 0);
    sl = 16; long long cs = SYS(288, ls, sa, &sl, 0x80000, 0, 0);
    CHECK(cs >= 3 && sa[4] == 127, "accept4 -> %lld", cs);
    CHECK(SYS(45, cs, buf, 64, 0, 0, 0) == 4 && !memcmp(buf, "ping", 4) && SYS(1, cs, "pong", 4, 0, 0, 0) == 4, "receive and answer");
    CHECK(SYS(0, cs, buf, 64, 0, 0, 0) == 0 && served, "the client got it and closed");
    struct { int fd; short want, got; } pf = {(int)ls, 1, 0};
    CHECK(SYS(7, &pf, 1, 30, 0, 0, 0) == 0, "poll: no one waits");
    int one = 1;
    CHECK(SYS(16, ls, 0x5421, &one, 0, 0, 0) == 0 && SYS(288, ls, 0, 0, 0, 0, 0) == -11, "accept without waiting gives EAGAIN");
    SYS(3, cs, 0, 0, 0, 0, 0); SYS(3, ls, 0, 0, 0, 0, 0);
    cs = SYS(41, 2, 1, 0, 0, 0, 0); sa[2] = 0; sa[3] = 1;
    CHECK(SYS(42, cs, sa, 16, 0, 0, 0) == -111, "no server gives ECONNREFUSED");
    SYS(3, cs, 0, 0, 0, 0, 0);
    CHECK(SYS(42, 1, sa, 16, 0, 0, 0) == -88, "connect of a file gives ENOTSOCK");
    { double x = 1.5, z = -2.25; unsigned long long m[5]; memcpy(&m[0], &x, 8); m[1] = 7; memcpy(&m[2], &z, 8); m[3] = 1ull << 40; m[4] = 5;
      CHECK(SYS(0x7002, mixed, m, 5, 0, 0, 0) == 1, "win32_call with floating-point arguments"); }

    /* Windows' own functions, and a window whose messages come back as events. */
    long long user32 = SYS(0x7000, "user32.dll", 0, 0, 0, 0, 0);
    CHECK(user32 > 0, "win32_library user32");
    long long metrics = SYS(0x7001, user32, "GetSystemMetrics", 0, 0, 0, 0);
    CHECK(metrics > 0 && SYS(0x7001, user32, "NoSuchFunction", 0, 0, 0, 0) == -2, "win32_symbol");
    long long k32 = SYS(0x7000, "kernel32.dll", 0, 0, 0, 0, 0);
    unsigned long long args[16] = {0};
    long long pid = SYS(0x7002, SYS(0x7001, k32, "GetCurrentProcessId", 0, 0, 0, 0), args, 0, 0, 0, 0);
    CHECK(pid == (long long)GetCurrentProcessId(), "win32_call GetCurrentProcessId -> %lld", pid);
    long long proc = SYS(0x7003, 0, 0, 0, 0, 0, 0);
    CHECK(proc > 0 && SYS(0x7003, 0, 0, 0, 0, 0, 0) == proc, "win32_window_procedure");
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = (WNDPROC)proc; wc.hInstance = GetModuleHandleW(0); wc.lpszClassName = L"RattleTest";
    args[0] = (unsigned long long)&wc;
    long long atom = SYS(0x7002, SYS(0x7001, user32, "RegisterClassW", 0, 0, 0, 0), args, 1, 0, 0, 0);
    CHECK(atom > 0, "RegisterClassW through win32_call");
    unsigned long long cw[12] = {0, (unsigned long long)L"RattleTest", (unsigned long long)L"Rattle", 0x00CF0000, 10, 10, 300, 200, 0, 0, (unsigned long long)wc.hInstance, 0};
    long long window = SYS(0x7002, SYS(0x7001, user32, "CreateWindowExW", 0, 0, 0, 0), cw, 12, 0, 0, 0);
    CHECK(window > 0, "CreateWindowExW (12 arguments) -> %llx", window);
    unsigned char ev[32]; int created = 0;
    while (SYS(0x7004, ev, 0, 0, 0, 0, 0) == 1) if (*(uint64_t*)(ev + 8) == 1 && *(uint64_t*)ev == (uint64_t)window) created = 1;
    CHECK(created, "WM_CREATE came back as an event");
    PostMessageW((HWND)window, 0x8001, 7, 9);
    MSG msg; int seen = 0;
    while (PeekMessageW(&msg, 0, 0, 0, 1)) DispatchMessageW(&msg);
    while (SYS(0x7004, ev, 0, 0, 0, 0, 0) == 1) if (*(uint64_t*)(ev + 8) == 0x8001 && *(uint64_t*)(ev + 16) == 7 && *(uint64_t*)(ev + 24) == 9) seen = 1;
    CHECK(seen, "a posted message came back with its arguments");
    SYS(0x7005, 1, 0, 0, 0, 0, 0); SendMessageW((HWND)window, WM_CLOSE, 0, 0);
    CHECK(IsWindow((HWND)window), "a window stays when its program handles WM_CLOSE");
    SYS(0x7005, 0, 0, 0, 0, 0, 0); SendMessageW((HWND)window, WM_CLOSE, 0, 0);
    CHECK(!IsWindow((HWND)window), "and closes by itself otherwise");
    int quit = 0;
    while (PeekMessageW(&msg, 0, 0, 0, 1)) if (msg.message == WM_QUIT) quit = 1;
    CHECK(quit, "destroying the window ends the message loop");
    while (SYS(0x7004, ev, 0, 0, 0, 0, 0) == 1) {}

    unsigned char *stack = VirtualAlloc(0, 1 << 20, MEM_COMMIT|MEM_RESERVE, PAGE_READWRITE);
    r = clone_call(disp, cell, stack + (1 << 20), child_main);
    CHECK(r == 1, "clone returns in the parent");
    for (int i = 0; i < 200 && !futex_word; i++) { long long ten[2] = {0, 10000000}; SYS(202, &futex_word, 0 | 128, 0, ten, 0, 0); }
    CHECK(child_ran == 1, "the child ran on its own stack and woke the parent");
    Sleep(50);

    fault_cases();
    rest_cases();

    printf("failures before prestart: %d\n", failures); fflush(stdout);
    enter_prestart();
    return 2;
}

/* Writes SizeOfStackReserve into this image's own header, in memory, where the start reads it. */
static void set_stack_size(uint64_t bytes) {
    unsigned char *image = (unsigned char *)GetModuleHandleW(0);
    uint64_t *field = (uint64_t *)(image + *(uint32_t *)(image + 0x3c) + 0x60);
    DWORD old;
    VirtualProtect(field, 8, PAGE_READWRITE, &old);
    *field = bytes;
    VirtualProtect(field, 8, old, &old);
}

// The prestart blob, followed by a stub where Linux's start code would be.
static void enter_prestart(void) {
    set_stack_size(stack_wanted);
    unsigned char *pre = VirtualAlloc(0, 8192, MEM_COMMIT|MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(pre, PRESTART, sizeof PRESTART);
    /* "old" as the argument: asks for what no processor has, to see what an old one says. */
    if (old_wanted) for (unsigned i = 0; i + 4 < sizeof PRESTART; i++) { unsigned v; memcpy(&v, pre + i, 4); if (v == 0x38c01000) { v = 0xffffffff; memcpy(pre + i, &v, 4); } }
    unsigned char *p = pre + sizeof PRESTART;
    *p++ = 0x48; *p++ = 0x89; *p++ = 0xe1;                       // mov rcx, rsp
    *p++ = 0x48; *p++ = 0xb8; uint64_t f = (uint64_t)check_linux_stack; memcpy(p, &f, 8); p += 8; // movabs rax, f
    *p++ = 0x48; *p++ = 0x83; *p++ = 0xe4; *p++ = 0xf0;         // and rsp, -16
    *p++ = 0x48; *p++ = 0x83; *p++ = 0xec; *p++ = 0x20;         // sub rsp, 32
    *p++ = 0xff; *p++ = 0xd0;                                    // call rax
    void (*entry)(void *) = (void (*)(void *))pre;
    // Enter as Windows would: rcx = the import table (the Rattle prefix's job).
    ((void (*)(void *))entry)(cell);
}

int main(int argc, char **argv) {
    old_wanted = argc > 1 && !strcmp(argv[1], "old");
    if (argc > 3 && !strcmp(argv[1], "fuzz")) { fuzz_seed = strtoull(argv[2], 0, 10); fuzz_count = strtoul(argv[3], 0, 10); }
    if (argc > 2 && !strcmp(argv[1], "pack")) pack_dir = argv[2];
    if (argc > 3 && !strcmp(argv[1], "child")) child_words = argv + 2;
    HANDLE t = CreateThread(0, 4 << 20, tests, 0, 0, 0);   /* commits 4 MiB */
    WaitForSingleObject(t, INFINITE);
    return 3;
}
