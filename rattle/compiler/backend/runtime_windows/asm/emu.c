/* Changed in a fork of github.com/qubitpage/rattle-windows: see NOTICE. */
/* Rattle Windows runtime: the Linux system calls that std makes, on top of Win32.
 *
 * Compiled with mingw-w64 into position-independent machine code that follows dispatch.S in the
 * same routine (see build.sh). It has no relocations, no C library and no writable static data:
 * its state is one block that it allocates on the first call and keeps in the runtime's cell.
 *
 * Linux descriptors are indexes into a table of Windows handles. Paths are UTF-8 with '/'; an
 * absolute Linux path "/c/x/y" means "C:\x\y", and "C:/x" or "C:\x" are taken as they are. Paths
 * that Windows gives back (getcwd) are given in the "/c/x" form, so std sees absolute paths. */

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long i64;
typedef int i32;
typedef u16 wchar;
typedef void *HANDLE;

#define API __attribute__((ms_abi))
#define NOINLINE __attribute__((noinline))

/* ------------------------------------------------------------------ the import table */
/* Offsets come from imports.py through iat.h, as slot numbers. */
#include "iat.h"
#define CALL(type, name) ((type)(iat[SLOT_##name]))

typedef void *(API *fn_VirtualAlloc)(void *, u64, u32, u32);
typedef i32 (API *fn_VirtualFree)(void *, u64, u32);
typedef HANDLE (API *fn_CreateFileW)(const wchar *, u32, u32, void *, u32, u32, HANDLE);
typedef i32 (API *fn_CloseHandle)(HANDLE);
typedef i32 (API *fn_ReadFile)(HANDLE, void *, u32, u32 *, void *);
typedef i32 (API *fn_WriteFile)(HANDLE, const void *, u32, u32 *, void *);
typedef i32 (API *fn_SetFilePointerEx)(HANDLE, i64, i64 *, u32);
typedef i32 (API *fn_SetEndOfFile)(HANDLE);
typedef i32 (API *fn_FlushFileBuffers)(HANDLE);
typedef u32 (API *fn_GetFileType)(HANDLE);
typedef u32 (API *fn_GetFileAttributesW)(const wchar *);
typedef i32 (API *fn_CreateDirectoryW)(const wchar *, void *);
typedef i32 (API *fn_RemoveDirectoryW)(const wchar *);
typedef i32 (API *fn_DeleteFileW)(const wchar *);
typedef i32 (API *fn_MoveFileExW)(const wchar *, const wchar *, u32);
typedef u32 (API *fn_GetCurrentDirectoryW)(u32, wchar *);
typedef i32 (API *fn_SetCurrentDirectoryW)(const wchar *);
typedef i32 (API *fn_MultiByteToWideChar)(u32, u32, const char *, i32, wchar *, i32);
typedef i32 (API *fn_WideCharToMultiByte)(u32, u32, const wchar *, i32, char *, i32, const char *, i32 *);
typedef u32 (API *fn_GetLastError)(void);
typedef i32 (API *fn_DuplicateHandle)(HANDLE, HANDLE, HANDLE, HANDLE *, u32, i32, u32);
typedef HANDLE (API *fn_GetCurrentProcess)(void);
typedef i32 (API *fn_TerminateProcess)(HANDLE, u32);
typedef i32 (API *fn_CreatePipe)(HANDLE *, HANDLE *, void *, u32);
typedef u32 (API *fn_GetCurrentProcessId)(void);
typedef u32 (API *fn_GetCurrentThreadId)(void);
typedef i32 (API *fn_GetConsoleMode)(HANDLE, u32 *);
typedef u32 (API *fn_GetActiveProcessorCount)(u16);
typedef void (API *fn_SRWLock)(void *);
typedef HANDLE (API *fn_GetStdHandle)(u32);
typedef i32 (API *fn_GetFileInformationByHandle)(HANDLE, void *);
typedef i32 (API *fn_GetFileInformationByHandleEx)(HANDLE, i32, void *, u32);
typedef i32 (API *fn_SetConsoleCP)(u32);
typedef i32 (API *fn_GetComputerNameA)(char *, u32 *);
typedef HANDLE (API *fn_LoadLibraryA)(const char *);
typedef void *(API *fn_GetProcAddress)(HANDLE, const char *);
typedef i32 (API *fn_VirtualProtect)(void *, u64, u32, u32 *);
typedef i64 (API *fn_DefWindowProcW)(HANDLE, u32, u64, i64);
typedef void (API *fn_PostQuitMessage)(i32);
typedef u64 (API *fn_any)(u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64);

/* ------------------------------------------------------------------ errors */
enum {
    EPERM = 1, ENOENT = 2, EINTR = 4, EIO = 5, EBADF = 9, EAGAIN = 11, ENOMEM = 12, EACCES = 13,
    EBUSY = 16, EEXIST = 17, EXDEV = 18, ENOTDIR = 20, EISDIR = 21, EINVAL = 22, EMFILE = 24,
    ENOTTY = 25, ENOSPC = 28, EROFS = 30, ESPIPE = 29, EPIPE = 32, ERANGE = 34, ENAMETOOLONG = 36, ENOSYS = 38,
    ENOTEMPTY = 39,
};

static i64 errno_of(u32 e) {
    switch (e) {
    case 2: case 3: case 15: case 161: case 123: return -ENOENT;   /* file, path, drive, bad name */
    case 5: case 19: return -EACCES;
    case 6: return -EBADF;
    case 8: case 14: return -ENOMEM;
    case 17: return -EXDEV;
    case 32: case 33: return -EBUSY;
    case 39: case 112: return -ENOSPC;
    case 80: case 183: return -EEXIST;
    case 87: case 131: return -EINVAL;                /* a bad argument, a seek before the start */
    case 109: case 232: return -EPIPE;
    case 145: return -ENOTEMPTY;
    case 206: return -ENAMETOOLONG;
    case 267: return -ENOTDIR;
    default: return -EIO;
    }
}

/* ------------------------------------------------------------------ state */
#define MAX_FDS 4096
#define DIR_BUFFER 65536
#define PATH_UNITS 32768
#define SCRATCH 64
#define PACK_PATH 1024
#define NOT_MINE ((i64)0x8000000000000000ull)

enum { K_FREE = 0, K_FILE, K_DIR, K_CONSOLE, K_PIPE, K_NULL, K_SOCKET, K_MEMORY };

#define NET_FUNCTIONS 21

struct fd {
    HANDLE handle;
    u32 kind;
    u32 flags;          /* Linux open flags */
    u8 *dir;            /* a directory's listing buffer or the bytes of a K_MEMORY file, VirtualAlloc'd */
    u32 dir_used, dir_at;
    u32 dir_done;
    u32 datagrams;      /* a socket of datagrams */
    u32 lock;           /* which of `fd_locks` guards this one: descriptors that share a file object share it */
    u32 packed;         /* a folder of the pack: how many of its names the listing has given */
    u32 device;         /* a character device that isn't a console: NUL, a serial port */
};

#define EVENTS 1024                  /* the queue's first size */
#define EVENTS_MOST (1u << 20)       /* and its last: 32 MiB */

struct event { u64 window, message, wparam, lparam; };

struct state {
    void *lock;                     /* SRWLOCK */
    void **iat;
    void *events_lock;              /* SRWLOCK, for the window procedure's queue */
    u32 events_head, events_count, events_room;
    struct event *events;            /* a ring of events_room, which doubles as it fills */
    u8 *procedure;                  /* the window procedure's thunk */
    HANDLE user32;
    void *procedure_default, *procedure_quit;
    u32 keeps_open;                 /* WM_CLOSE is left to the program */
    u32 typed_at, typed_end;        /* what was read from the console and not yet given, in `typed` */
    u8 typed[4096];
    void *net[NET_FUNCTIONS];       /* Winsock's functions, in the order of the N_ enum */
    struct fd fds[MAX_FDS];
    wchar path_a[PATH_UNITS];       /* scratch for one path, under the lock */
    wchar path_b[PATH_UNITS];
    /* The calls on files run beside each other (file_call). Who uses a descriptor's handle or buffer there holds its
       lock; who closes or replaces one holds `lock` and then that. Never `lock` after it. A file object has one position,
       so a read at an offset, which moves it and puts it back, holds the same lock as each other read of that object. */
    void *fd_locks[MAX_FDS];        /* SRWLOCKs */
    wchar *scratch[SCRATCH];        /* paths of the calls that run beside each other */
    u32 scratch_busy[SCRATCH];
    u64 renaming[PATH_UNITS / 4 + 4]; /* a FILE_RENAME_INFO with its path, under the lock */
    const u8 *pack;                 /* the mapped pack, or 0; set once, before any thread but the first runs */
    u64 pack_size;
    wchar pack_root[PACK_PATH];     /* the folder that the pack's root stands for */
};

#define O_ACCMODE 3
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0x40
#define O_EXCL 0x80
#define O_TRUNC 0x200
#define O_APPEND 0x400
#define O_NONBLOCK 0x800
#define O_DIRECTORY 0x10000
#define O_PATH 0x200000
#define AT_FDCWD (-100)
#define AT_REMOVEDIR 0x200
#define AT_EMPTY_PATH 0x1000

static void *zero(void *p, u64 n) { u8 *b = p; while (n--) *b++ = 0; return p; }

/* gcc may call these for struct copies even when freestanding. */
__attribute__((used)) void *memset(void *p, int c, u64 n) { u8 *b = p; while (n--) *b++ = (u8)c; return p; }
__attribute__((used)) void *memcpy(void *d, const void *s, u64 n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }

static void pack_load(void **iat, struct state *st);

static struct state *init(void **iat, u64 *cell) {
    struct state *st = CALL(fn_VirtualAlloc, VirtualAlloc)(0, sizeof(struct state), 0x3000, 4);
    if (!st) return 0;
    for (u32 i = 0; i < 3; i++) {
        HANDLE h = CALL(fn_GetStdHandle, GetStdHandle)((u32)(-10 - (i32)i));
        st->fds[i].handle = h;
        u32 type = h ? CALL(fn_GetFileType, GetFileType)(h) : 0;
        /* NUL is a character device as a console is, and only a console has a mode. ReadFile and WriteFile serve the other
           devices: they are read as a pipe is, and reading NUL gives the end. */
        u32 mode;
        int console = type == 2 && (CALL(fn_GetConsoleMode, GetConsoleMode)(h, &mode) || CALL(fn_GetLastError, GetLastError)() == 5);
        st->fds[i].device = type == 2 && !console;
        /* A program with windows has no standard streams: like /dev/null then. */
        st->fds[i].kind = !h || h == (HANDLE)(i64)-1 ? K_NULL : console ? K_CONSOLE : type == 2 || type == 3 ? K_PIPE : K_FILE;
        st->fds[i].flags = i == 0 ? 0 : O_WRONLY;
        st->fds[i].lock = 0;       /* the three may be one file object, as with 2>&1 */
    }
    CALL(fn_SetConsoleCP, SetConsoleOutputCP)(65001);   /* UTF-8 on the console */
    CALL(fn_SetConsoleCP, SetConsoleCP)(65001);
    st->iat = iat;
    pack_load(iat, st);
    /* Two threads may both make the program's first call here: the one that comes second takes the other's. */
    u64 first = __sync_val_compare_and_swap(&cell[0], 0, (u64)st);
    if (first) { CALL(fn_VirtualFree, VirtualFree)(st, 0, 0x8000); return (struct state *)first; }
    return st;
}

/* A descriptor is a 32-bit argument, whose register's upper half says nothing. */
static struct fd *fd_of(struct state *st, i64 fd) {
    fd = (i32)fd;
    if (fd < 0 || fd >= MAX_FDS || st->fds[fd].kind == K_FREE) return 0;
    return &st->fds[fd];
}

static i64 new_fd(struct state *st, HANDLE h, u32 kind, u32 flags) {
    for (i64 i = 0; i < MAX_FDS; i++) {
        if (st->fds[i].kind == K_FREE) {
            zero(&st->fds[i], sizeof(struct fd));
            st->fds[i].handle = h;
            st->fds[i].kind = kind;
            st->fds[i].flags = flags;
            st->fds[i].lock = (u32)i;
            return i;
        }
    }
    return -EMFILE;
}

/* ------------------------------------------------------------------ paths */
static u64 cstrlen(const char *s) { u64 n = 0; while (s[n]) n++; return n; }
static int same_text(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

typedef u32 (API *fn_GetFullPathNameW)(const wchar *, u32, wchar *, wchar **);
typedef u32 (API *fn_GetTempPathW)(u32, wchar *);

static void *of_kernel(void **iat, const char *name) {
    HANDLE kernel = CALL(fn_LoadLibraryA, LoadLibraryA)("kernel32.dll");
    return (void *)CALL(fn_GetProcAddress, GetProcAddress)(kernel, name);
}

static int is_separator(int c) { return c == '/' || c == '\\'; }
static int is_letter(int c) { return (c | 0x20) >= 'a' && (c | 0x20) <= 'z'; }
static int starts_with(const char *s, const char *start) { while (*start) if (*s++ != *start++) return 0; return 1; }

/* A full path below starts with "\\?\": Windows takes such a path as it is written, so a name keeps the dot or space at its
   end, and a path may be longer than 260. Its root, "\\?\C:" or "\\?\UNC\server\share", is what ".." doesn't remove. */
static u64 root_length(const wchar *w) {
    u64 at = 4, parts = 1;
    if (w[4] == 'U' && w[5] == 'N' && w[6] == 'C' && w[7] == '\\') { at = 8; parts = 2; }
    while (parts--) {
        while (w[at] && w[at] != '\\') at++;
        if (parts && w[at]) at++;
    }
    return at;
}

/* Writes `from`, a full path of Windows, into `out` in that form, without a separator at its end. */
static i64 verbatim(const wchar *from, wchar *out) {
    const char *lead = "\\\\?\\";
    u64 at = 0;
    if (from[0] == '\\' && from[1] == '\\') {
        if (from[2] == '?' && from[3] == '\\') from += 4;
        else { from += 2; lead = "\\\\?\\UNC\\"; }
    }
    while (*lead) out[at++] = (u8)*lead++;
    while (*from && at < PATH_UNITS - 2) out[at++] = *from++;
    if (*from) return -ENAMETOOLONG;
    while (at > 4 && out[at - 1] == '\\') at--;
    out[at] = 0;
    return (i64)at;
}

/* The current folder in that form. It is asked for further along in `out` than verbatim() writes, so that no other room
   is needed: these frames are on a stack that nothing probes, and stay small. */
static i64 current_folder(void **iat, wchar *out) {
    u32 n = CALL(fn_GetCurrentDirectoryW, GetCurrentDirectoryW)(PATH_UNITS - 16, out + 8);
    if (!n || n >= PATH_UNITS - 16) return -ENAMETOOLONG;
    return verbatim(out + 8, out);
}

/* Whether `s` starts as a device's name does in some version of Windows: CON (with CONIN$ and CONOUT$), PRN, AUX, NUL,
   COM, LPT or CLOCK$, in any case. */
static int starts_as_device(const wchar *s) {
    for (const char *start = "con\0prn\0aux\0nul\0com\0lpt\0clo\0"; *start; start += 4)
        if ((s[0] | 0x20) == start[0] && (s[1] | 0x20) == start[1] && (s[2] | 0x20) == start[2]) return 1;
    return 0;
}

/* Windows takes a few names, such as NUL and COM1, for devices. Which ones, and where, differs between its versions, so
   it is asked about `name`, the path as it would be written without "\\?\". Such a path is refused: taken exactly, it would
   make a file that other programs can't remove. `last` is its last part. The question costs more than the rest of the
   conversion, so only a name that starts as a device's does is asked about. */
static int is_device(void **iat, const wchar *name, const wchar *last) {
    wchar full[32];
    if (!starts_as_device(last)) return 0;
    fn_GetFullPathNameW get = (fn_GetFullPathNameW)of_kernel(iat, "GetFullPathNameW");
    u32 n = get ? get(name, 32, full, 0) : 0;
    return n >= 4 && n < 32 && full[0] == '\\' && full[1] == '\\' && full[2] == '.' && full[3] == '\\';
}

/* A name of Windows is units of UTF-16, where half of a pair may stand alone. std's names are bytes: such a half is the
   three bytes that its number takes in UTF-8 ("WTF-8"), so that a name that was listed is the name that opens. Other bytes
   that are no UTF-8 are no name, and nor is a pair written as two halves, which would be a second spelling of a name. */
static i64 name_units(const char *from, u64 count, wchar *out, u64 room) {
    const u8 *s = (const u8 *)from;
    u64 at = 0;
    int high = 0;
    for (u64 i = 0; i < count;) {
        u32 c = s[i], more = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 4;
        if (more == 4 || i + more >= count) return -EINVAL;
        if (more) c &= 0x3f >> more;
        for (u32 k = 1; k <= more; k++) {
            if ((s[i + k] & 0xc0) != 0x80) return -EINVAL;
            c = c << 6 | (s[i + k] & 0x3f);
        }
        if ((more == 1 && c < 0x80) || (more == 2 && c < 0x800) || (more == 3 && c < 0x10000) || c > 0x10ffff) return -EINVAL;
        if (high && c >= 0xdc00 && c < 0xe000) return -EINVAL;
        high = c >= 0xd800 && c < 0xdc00;
        if (at + 2 > room) return -ENAMETOOLONG;
        if (c >= 0x10000) {
            out[at++] = (wchar)(0xd800 + ((c - 0x10000) >> 10));
            out[at++] = (wchar)(0xdc00 + ((c - 0x10000) & 0x3ff));
        } else out[at++] = (wchar)c;
        i += more + 1;
    }
    return (i64)at;
}

/* The other way: the bytes of `count` units, or -ERANGE if `room` doesn't take them. */
static i64 name_bytes(const wchar *w, u64 count, char *out, u64 room) {
    u64 at = 0;
    for (u64 i = 0; i < count; i++) {
        u32 c = w[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < count && w[i + 1] >= 0xdc00 && w[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (w[++i] - 0xdc00);
        u32 more = c < 0x80 ? 0 : c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
        if (at + more + 1 > room) return -ERANGE;
        out[at++] = (char)(more ? (0xf00 >> (more + 1) & 0xff) | (c >> (6 * more)) : c);
        for (u32 k = more; k; k--) out[at++] = (char)(0x80 | ((c >> (6 * (k - 1))) & 0x3f));
    }
    return (i64)at;
}

/* The errno of a call on the path `w` that failed with `e`. Windows says "no such path" where Linux says ENOTDIR: the
   path goes through a file. So the folders above are looked at, the nearest first. */
static i64 path_errno(void **iat, const wchar *w, u32 e) {
    if (e != 3) return errno_of(e);                       /* ERROR_PATH_NOT_FOUND */
    wchar *p = (wchar *)w;                                /* cut for a moment, and put back */
    u64 root = root_length(p), end = 0;
    while (p[end]) end++;
    while (end-- > root) {
        if (p[end] != '\\' || end <= root) continue;
        p[end] = 0;
        u32 attributes = CALL(fn_GetFileAttributesW, GetFileAttributesW)(p);
        p[end] = '\\';
        if (attributes != 0xffffffffu) return attributes & 0x10 /* a folder */ ? -ENOENT : -ENOTDIR;
    }
    return -ENOENT;
}

/* Converts a Linux path to a Windows one in `out` (PATH_UNITS units). `base` is the directory that
 * a relative path is in, or 0 for the current directory. Returns the length, or a negative errno.
 *
 * The path that comes out is full, has "\\?\" in front and no "." or "..": it names what the Linux path says, part by part,
 * and Windows changes none of them. */
static i64 win_path(void **iat, const char *path, const wchar *base, wchar *out) {
    u64 n = cstrlen(path);
    if (n == 0) return -ENOENT;
    if (n >= PATH_UNITS / 2) return -ENAMETOOLONG;
    const char *p = path;
    /* std takes a path apart at '/' alone. So a program that refuses ".." in a name that it was given wouldn't see one next
       to a '\\', which Windows takes for a separator too. Nor would it see a colon, which on Windows names a hidden stream of
       a file. Neither gets through here. */
    for (u64 i = 0; i < n; i++) {
        if (p[i] == ':' && !(i == 1 && is_letter(p[0]))) return -EINVAL;
        if (p[i] == '.' && p[i + 1] == '.') {
            int starts = i == 0 || is_separator(p[i - 1]), ends = p[i + 2] == 0 || is_separator(p[i + 2]);
            if (starts && ends && ((i && p[i - 1] == '\\') || p[i + 2] == '\\')) return -EINVAL;
        }
    }
    /* Windows' own names of pipes and devices go as they are written. */
    if (starts_with(p, "\\\\.\\") || starts_with(p, "\\\\?\\")) {
        i64 m = name_units(p, n, out, PATH_UNITS - 1);
        if (m > 0) out[m] = 0;
        return m;
    }

    /* Where the path starts: `from`, a full path of Windows, or with none the current folder. `only_root`: of that, the
       root alone. */
    wchar drive[4] = {0, ':', '\\', 0};
    const wchar *from = base;
    int only_root = 0, share = 0;
    if (p[0] == '/') {
        /* On Linux "//x" is "/x", and on Windows another computer's share. */
        while (is_separator(p[1])) p++;
        /* "/c" or "/c/..." is drive C. "/" alone, or "/x/..." with a longer first part, is the
           current drive's root. */
        if (starts_with(p + 1, "tmp") && (p[4] == '/' || p[4] == 0)) {
            /* The user's folder for temporary files, as in Git Bash: std's temp_dir says "/tmp", and Windows has no such
               folder. A folder \tmp of a drive is "/c/tmp". */
            fn_GetTempPathW get = (fn_GetTempPathW)of_kernel(iat, "GetTempPathW");
            u32 m = get ? get(PATH_UNITS - 16, out + 8) : 0;
            if (!m || m >= PATH_UNITS - 16) return -ENOENT;
            from = out + 8;
            p += 4;
        } else if (is_letter(p[1]) && (p[2] == '/' || p[2] == 0)) {
            drive[0] = (wchar)(p[1] & ~0x20);
            from = drive;
            p += 2;
        } else {
            from = 0;
            only_root = 1;
        }
    } else if (is_letter(p[0]) && p[1] == ':') {
        drive[0] = (wchar)(p[0] & ~0x20);
        if (is_separator(p[2])) from = drive;
        else {
            /* "c:x" is from where drive C is now. */
            fn_GetFullPathNameW get = (fn_GetFullPathNameW)of_kernel(iat, "GetFullPathNameW");
            drive[2] = 0;
            u32 m = get ? get(drive, PATH_UNITS - 16, out + 8, 0) : 0;
            if (!m || m >= PATH_UNITS - 16) return -ENOENT;
            from = out + 8;
        }
        p += 2;
    } else if (p[0] == '\\' && p[1] == '\\') {
        share = 1;                                        /* another computer, spelled as Windows does */
    } else if (p[0] == '\\') {
        from = 0;
        only_root = 1;
    }

    i64 len = share ? verbatim(L"\\\\?\\UNC", out) : from ? verbatim(from, out) : current_folder(iat, out);
    if (len < 0) return len;
    u64 at = (u64)len;
    if (share) {
        /* The server and the share are the root. */
        for (int part = 0; part < 2; part++) {
            while (is_separator(*p)) p++;
            u64 count = 0;
            while (p[count] && !is_separator(p[count])) count++;
            if (!count) return -ENOENT;
            out[at++] = '\\';
            i64 m = name_units(p, count, out + at, PATH_UNITS - 2 - at);
            if (m < 0) return m;
            at += (u64)m;
            p += count;
        }
        out[at] = 0;
    }
    u64 root = share ? at : root_length(out);
    if (only_root) at = root;

    u64 last = 0;                                          /* where the last part of the path begins in `out` */
    for (;;) {
        while (is_separator(*p)) p++;
        if (!*p) break;
        u64 count = 0;
        while (p[count] && !is_separator(p[count])) count++;
        if (count == 1 && p[0] == '.') { p += 1; continue; }
        if (count == 2 && p[0] == '.' && p[1] == '.') {
            while (at > root && out[at - 1] != '\\') at--;
            if (at > root) at--;
            last = 0;
            p += 2;
            continue;
        }
        if (at >= PATH_UNITS - 2) return -ENAMETOOLONG;
        out[at++] = '\\';
        i64 m = name_units(p, count, out + at, PATH_UNITS - 2 - at);
        if (m < 0) return m;
        if (m > 255) return -ENAMETOOLONG;
        last = at;
        at += (u64)m;
        p += count;
    }
    if (at == root) out[at++] = '\\';                      /* the root folder itself */
    out[at] = 0;
    if (last) {
        /* A name alone is read as a device more often than the same name in a folder that is written out. */
        int alone = !base && path[1] != ':';
        for (u64 i = 0; alone && i < n; i++) alone = !is_separator(path[i]);
        const wchar *plain = !alone && out[5] == ':' ? out + 4 : out + last;
        if (is_device(iat, plain, out + last)) return -EACCES;
    }
    return (i64)at;
}

/* The directory of `dirfd`, as a Windows path, or 0 for the current directory. */
static const wchar *dir_base(struct state *st, i64 dirfd, i64 *error) {
    *error = 0;
    dirfd = (i32)dirfd;
    if (dirfd == AT_FDCWD) return 0;
    struct fd *f = fd_of(st, dirfd);
    if (!f) { *error = -EBADF; return 0; }
    if (f->kind != K_DIR || !f->dir) { *error = -ENOTDIR; return 0; }
    return (const wchar *)(f->dir + DIR_BUFFER);   /* the path is kept after the listing buffer */
}

/* Windows path -> "/c/x" form, UTF-8, into buf. Returns length without the null or -ERANGE. A folder of another computer
   stays "\\server\share/x", which win_path takes back. */
static i64 linux_path(void **iat, const wchar *w, char *buf, u64 size) {
    u64 at = 0;
    int share = 0;
    if (w[0] == '\\' && w[1] == '\\' && w[2] == '?' && w[3] == '\\') {
        w += 4;
        if (w[0] == 'U' && w[1] == 'N' && w[2] == 'C' && w[3] == '\\') { w += 4; share = 1; }
    } else if (w[0] == '\\' && w[1] == '\\') {
        w += 2;
        share = 1;
    }
    if (share) {
        if (size < 4) return -ERANGE;
        buf[at++] = '\\';
        buf[at++] = '\\';
    } else if (w[0] && w[1] == ':') {
        if (size < 4) return -ERANGE;
        buf[at++] = '/';
        buf[at++] = (char)(w[0] | 0x20);
        w += 2;
    }
    u64 from = at, units = 0;
    while (w[units]) units++;
    i64 n = size > at ? name_bytes(w, units, buf + at, size - at - 1) : -ERANGE;
    if (n < 0) return n;
    at += (u64)n;
    buf[at] = 0;
    int parts = 0;
    for (u64 i = from; i < at; i++) if (buf[i] == '\\' && (!share || ++parts > 1)) buf[i] = '/';
    if (at > 2 && buf[at - 1] == '/') buf[--at] = 0;
    if (at == 2 && buf[0] == '/') { buf[at++] = '/'; buf[at] = 0; }
    return (i64)at;
}

/* ------------------------------------------------------------------ files */
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_READ_ATTRIBUTES 0x80u
#define FILE_SHARE_ALL 7u
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000u
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#define FILE_ATTRIBUTE_READONLY 0x1u
#define INVALID_HANDLE ((HANDLE)(i64)-1)

#define FILE_FLAG_OPEN_REPARSE_POINT 0x00200000u
#define FILE_ATTRIBUTE_REPARSE_POINT 0x400u
#define O_NOFOLLOW 0x20000
#define ELOOP 40

/* Whether a reparse point leads to another file or folder: a symbolic link or a junction. Other kinds, such as a file that
   OneDrive hasn't fetched yet, are files like any. */
static int leads_on(u32 attributes, u32 tag) {
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && (tag == 0xa000000c || tag == 0xa0000003);
}

/* The same of an open file. What was opened without FILE_FLAG_OPEN_REPARSE_POINT is never one. */
static int is_link(void **iat, HANDLE h) {
    u32 info[2] = {0, 0};                                 /* FILE_ATTRIBUTE_TAG_INFO */
    return CALL(fn_GetFileInformationByHandleEx, GetFileInformationByHandleEx)(h, 9, info, 8) && leads_on(info[0], info[1]);
}

/* And of a path. */
static int is_link_at(void **iat, const wchar *path) {
    HANDLE h = CALL(fn_CreateFileW, CreateFileW)(path, FILE_READ_ATTRIBUTES, FILE_SHARE_ALL, 0, 3,
                                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, 0);
    if (h == INVALID_HANDLE) return 0;
    int is = is_link(iat, h);
    CALL(fn_CloseHandle, CloseHandle)(h);
    return is;
}

/* What a handle of O_APPEND may do: FILE_GENERIC_WRITE without FILE_WRITE_DATA. Windows then puts each write at the end of
   the file, as one step even among processes. */
#define APPEND_ONLY 0x00120114u

typedef HANDLE (API *fn_ReOpenFile)(HANDLE, u32, u32, u32);

/* Makes the open file `length` bytes long, and leaves its position. `reopens`: the handle only appends or reads, so it
   may not, and another handle of the same file is asked for. */
static i64 set_length(void **iat, HANDLE h, i64 length, int reopens) {
    i64 saved = 0;
    CALL(fn_SetFilePointerEx, SetFilePointerEx)(h, 0, &saved, 1);
    fn_ReOpenFile reopen = reopens ? (fn_ReOpenFile)of_kernel(iat, "ReOpenFile") : 0;
    HANDLE writes = reopen ? reopen(h, GENERIC_WRITE, FILE_SHARE_ALL, 0) : h;
    if (writes == INVALID_HANDLE) return errno_of(CALL(fn_GetLastError, GetLastError)());
    i32 ok = CALL(fn_SetFilePointerEx, SetFilePointerEx)(writes, length, 0, 0) && CALL(fn_SetEndOfFile, SetEndOfFile)(writes);
    u32 e = ok ? 0 : CALL(fn_GetLastError, GetLastError)();
    if (writes != h) CALL(fn_CloseHandle, CloseHandle)(writes);
    else CALL(fn_SetFilePointerEx, SetFilePointerEx)(h, saved, 0, 0);
    return ok ? 0 : errno_of(e);
}

/* Opens the path in `w` as `flags` ask. Uses no state, so that opens of several threads don't wait for one another. */
static i64 new_fd(struct state *st, HANDLE h, u32 kind, u32 flags);

/* ------------------------------------------------------------------ the pack */
/* A toolchain's files in one mapped file, so that a start asks Windows for none of them. The format, and the reader that
   is proved, are in pack/src/lib.rt: this reads the same. RATTLE_PACK names the file, and RATTLE_PACK_ROOT the folder
   that its root stands for. A name that the pack lacks, or has in another case, is asked of the disk as before. */
typedef u32 (API *fn_GetEnvironmentVariableW)(const wchar *, wchar *, u32);
typedef i32 (API *fn_GetFileSizeEx)(HANDLE, u64 *);
typedef HANDLE (API *fn_CreateFileMappingW)(HANDLE, void *, u32, u32, u32, const wchar *);
typedef const u8 *(API *fn_MapViewOfFile)(HANDLE, u32, u32, u32, u64);

struct node { const u8 *name; u64 name_length, kind, first, length; };

/* The number in `width` bytes at `at`, if the pack holds them and it is below 2^32. */
static u64 pack_number(struct state *st, u64 at, u32 width) {
    if (at + width > st->pack_size) return ~0ull;
    u64 n = 0;
    for (u32 i = width; i; i--) n = n << 8 | st->pack[at + i - 1];
    return n >> 32 ? ~0ull : n;
}

static int pack_entry(struct state *st, u64 index, struct node *e) {
    if (index >= st->pack_size / 32) return 0;
    u64 at = 32 + index * 32;
    u64 name = pack_number(st, at, 4);
    e->name_length = pack_number(st, at + 4, 4);
    e->kind = pack_number(st, at + 8, 8);
    e->first = pack_number(st, at + 16, 8);
    e->length = pack_number(st, at + 24, 8);
    if (name == ~0ull || e->name_length == ~0ull || e->kind > 1 || e->first == ~0ull || e->length == ~0ull) return 0;
    if (name + e->name_length > st->pack_size || (e->kind == 0 && e->first + e->length > st->pack_size)) return 0;
    e->name = st->pack + name;
    return 1;
}

/* The child of this folder with exactly this name, or -1. */
static i64 pack_child(struct state *st, u64 folder, const u8 *name, u64 n) {
    struct node f, c;
    if (!pack_entry(st, folder, &f) || f.kind != 1) return -1;
    for (u64 i = f.first; i < f.first + f.length && pack_entry(st, i, &c); i++) {
        if (c.name_length != n) continue;
        u64 k = 0;
        while (k < n && c.name[k] == name[k]) k++;
        if (k == n) return (i64)i;
    }
    return -1;
}

/* The next part of a path, as written. */
static int next_part(const wchar **at, const wchar **from, u64 *n) {
    const wchar *p = *at;
    while (*p == '\\' || *p == '/') p++;
    if (!*p) return 0;
    *from = p;
    while (*p && *p != '\\' && *p != '/') p++;
    *n = (u64)(p - *from);
    *at = p;
    return 1;
}

static const wchar *unverbatim(const wchar *w) {
    return w[0] == '\\' && w[1] == '\\' && w[2] == '?' && w[3] == '\\' ? w + 4 : w;
}

/* The entry that `w` names, part by part and byte for byte, or -1. `w` is full, or from the current folder. */
static i64 pack_find(void **iat, struct state *st, const wchar *w) {
    if (!st->pack) return -1;
    wchar cwd[PACK_PATH];
    if (w[0] == '\\' && w[1] == '\\' && w[2] == '?' && w[3] == '\\' && w[4] == 'U' && w[5] == 'N' && w[6] == 'C') return -1;
    w = unverbatim(w);
    const wchar *at = w, *then = 0;
    if (w[0] == '\\' && w[1] == '\\') return -1;
    if (!(w[0] && w[1] == ':')) {
        u32 n = CALL(fn_GetCurrentDirectoryW, GetCurrentDirectoryW)(PACK_PATH, cwd);
        if (!n || n >= PACK_PATH) return -1;
        at = unverbatim(cwd);
        if (w[0] == '\\') ((wchar *)at)[2] = 0;          /* from the root of the current drive */
        then = w;
    }
    const wchar *root = st->pack_root, *from, *part;
    i64 node = 0;
    u64 n, m;
    int in_root = 1;
    for (;;) {
        if (!next_part(&at, &from, &n)) {
            if (!then) break;
            at = then;
            then = 0;
            continue;
        }
        if (n == 1 && from[0] == '.') continue;
        if (n == 2 && from[0] == '.' && from[1] == '.') return -1;
        if (in_root) {
            if (next_part(&root, &part, &m)) {
                if (m != n) return -1;
                for (u64 i = 0; i < n; i++) if (part[i] != from[i]) return -1;
                continue;
            }
            in_root = 0;
        }
        u8 name[768];
        i32 size = CALL(fn_WideCharToMultiByte, WideCharToMultiByte)(65001, 0, from, (i32)n, (char *)name, sizeof name, 0, 0);
        if (size <= 0 || (node = pack_child(st, (u64)node, name, (u64)size)) < 0) return -1;
    }
    if (in_root && next_part(&root, &part, &m)) return -1;
    return node;
}

/* A file of the pack is what a program reads, whatever lies on the disk: to remove or rename one would change nothing
   that it sees, so it is refused. */
static int packed_file(void **iat, struct state *st, const wchar *w) {
    i64 node = pack_find(iat, st, w);
    struct node e;
    return node >= 0 && pack_entry(st, (u64)node, &e) && !e.kind;
}

static void say(void **iat, struct state *st, const void *text, u32 length) {
    u32 put;
    CALL(fn_WriteFile, WriteFile)(st->fds[2].handle, text, length, &put, 0);
}
#define SAY(text) say(iat, st, text, sizeof text - 1)

/* Whoever gives a run a pack counts on it: a stage leaves out the files that the pack holds, and a program that went on
   without it would say that they are missing, which reads as a fault of what it checks. So it ends at once and says why,
   with 2, which answers nothing. `error` is Windows', or 0 for a file that is no pack. */
static NOINLINE void pack_refused(void **iat, struct state *st, const wchar *file, u32 error) {
    i32 n = CALL(fn_WideCharToMultiByte, WideCharToMultiByte)(65001, 0, file, -1, (char *)st->typed, sizeof st->typed, 0, 0);
    SAY("error: the pack ");
    if (n > 1) say(iat, st, st->typed, (u32)n - 1);
    if (error == 32 || error == 33) {
        /* In the words of Linux, by which `coil` knows that the program is to be started again. */
        SAY(" can't be read: Device or resource busy\n");
    } else if (error) {
        char digits[10];
        u32 at = sizeof digits;
        do digits[--at] = (char)('0' + error % 10); while (error /= 10);
        SAY(" can't be read: Windows error ");
        say(iat, st, digits + at, sizeof digits - at);
        SAY("\n");
    } else {
        SAY(" can't be read: it is no pack\n");
    }
    CALL(fn_TerminateProcess, TerminateProcess)((HANDLE)(i64)-1, 2);
    __builtin_unreachable();
}

/* Maps the pack that the environment names, if it does. */
static void pack_load(void **iat, struct state *st) {
    HANDLE kernel = CALL(fn_LoadLibraryA, LoadLibraryA)("kernel32.dll");
#define OF_KERNEL(name) fn_##name name = (fn_##name)CALL(fn_GetProcAddress, GetProcAddress)(kernel, #name)
    OF_KERNEL(GetEnvironmentVariableW);
    OF_KERNEL(GetFileSizeEx);
    OF_KERNEL(CreateFileMappingW);
    OF_KERNEL(MapViewOfFile);
#undef OF_KERNEL
    if (!GetEnvironmentVariableW || !GetFileSizeEx || !CreateFileMappingW || !MapViewOfFile) return;
    wchar file[PACK_PATH], root[PACK_PATH];
    u32 f = GetEnvironmentVariableW(L"RATTLE_PACK", file, PACK_PATH);
    u32 r = GetEnvironmentVariableW(L"RATTLE_PACK_ROOT", root, PACK_PATH);
    if (!f) return;
    if (f >= PACK_PATH) pack_refused(iat, st, L"of RATTLE_PACK", 206 /* ERROR_FILENAME_EXCED_RANGE */);
    if (!r || r >= PACK_PATH) pack_refused(iat, st, file, 203 /* ERROR_ENVVAR_NOT_FOUND */);
    const wchar *from = unverbatim(root);
    for (u32 i = 0; (st->pack_root[i] = from[i]) != 0; i++) {}
    HANDLE h = CALL(fn_CreateFileW, CreateFileW)(file, GENERIC_READ, 1 | 4, 0, 3, 0, 0);
    if (h == INVALID_HANDLE) pack_refused(iat, st, file, CALL(fn_GetLastError, GetLastError)());
    u64 size = 0;
    if (!GetFileSizeEx(h, &size)) pack_refused(iat, st, file, CALL(fn_GetLastError, GetLastError)());
    if (size < 32) pack_refused(iat, st, file, 0);
    HANDLE mapping = CreateFileMappingW(h, 0, 2, 0, 0, 0);
    if (!mapping) pack_refused(iat, st, file, CALL(fn_GetLastError, GetLastError)());
    CALL(fn_CloseHandle, CloseHandle)(h);
    const u8 *view = MapViewOfFile(mapping, 4, 0, 0, 0);
    if (!view) pack_refused(iat, st, file, CALL(fn_GetLastError, GetLastError)());
    CALL(fn_CloseHandle, CloseHandle)(mapping);
    for (u32 i = 0; i < 8; i++) if (view[i] != (u8)"RTPACK1"[i]) pack_refused(iat, st, file, 0);
    st->pack_size = size;
    st->pack = view;
}

static i64 open_path(void **iat, const wchar *w, u64 flags, HANDLE *out, int *out_dir) {
    u32 attributes = 0xffffffffu;
    int exists = 0, is_dir = 0;
    /* A plain open for reading needs nothing from the path beforehand: it opens, and asks the handle what it got. */
    int plain = (flags & O_ACCMODE) == 0 && !(flags & (O_CREAT | O_EXCL | O_TRUNC | O_NOFOLLOW | O_DIRECTORY | O_PATH));
    if (!plain) {
        attributes = CALL(fn_GetFileAttributesW, GetFileAttributesW)(w);
        exists = attributes != 0xffffffffu;
        is_dir = exists && (attributes & FILE_ATTRIBUTE_DIRECTORY);
    }
    if ((flags & O_DIRECTORY) && exists && !is_dir) return -ENOTDIR;
    if ((flags & O_DIRECTORY) && !exists) return path_errno(iat, w, CALL(fn_GetLastError, GetLastError)());
    if (is_dir && (flags & (O_ACCMODE | O_TRUNC)) != 0 && !(flags & O_PATH)) return -EISDIR;

    u32 access = 0;
    if (flags & O_PATH) access = FILE_READ_ATTRIBUTES;
    else if ((flags & O_ACCMODE) == O_WRONLY) access = GENERIC_WRITE;
    else if ((flags & O_ACCMODE) == O_RDWR) access = GENERIC_READ | GENERIC_WRITE;
    else access = GENERIC_READ;
    int appends = (flags & O_APPEND) && (flags & O_ACCMODE) != 0 && !(flags & O_PATH);
    if (appends) access = APPEND_ONLY | ((flags & O_ACCMODE) == O_RDWR ? GENERIC_READ : 0);
    if (is_dir) access = GENERIC_READ;

    /* O_TRUNC cuts the file once it is open. CREATE_ALWAYS and TRUNCATE_EXISTING would refuse a hidden file, which Linux
       has no such thing as, and a handle that only appends. */
    u32 disposition = 3;                                  /* OPEN_EXISTING */
    if ((flags & O_CREAT) && (flags & O_EXCL)) disposition = 1;   /* CREATE_NEW */
    else if (flags & O_CREAT) disposition = 4;           /* OPEN_ALWAYS */

    /* With O_NOFOLLOW the link itself is opened, and then refused, so that nothing can put a link there in between. */
    u32 how = flags & O_NOFOLLOW ? FILE_FLAG_OPEN_REPARSE_POINT : 0;
    if (how && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && exists && !is_link_at(iat, w)) how = 0;
    if (how && exists && (flags & O_TRUNC) && is_link_at(iat, w)) return -ELOOP;
    HANDLE h = CALL(fn_CreateFileW, CreateFileW)(w, access, FILE_SHARE_ALL, 0, disposition,
                                                 FILE_FLAG_BACKUP_SEMANTICS | 0x80 | how, 0);
    if (h == INVALID_HANDLE) return path_errno(iat, w, CALL(fn_GetLastError, GetLastError)());
    /* OPEN_ALWAYS says whether the file was there: only then is there something to cut. */
    int was_there = disposition == 3 || (disposition == 4 && CALL(fn_GetLastError, GetLastError)() == 183);
    if (how && is_link(iat, h)) { CALL(fn_CloseHandle, CloseHandle)(h); return -ELOOP; }
    if (plain) {
        u8 standard[24];                                  /* FILE_STANDARD_INFO: its byte 21 says "a folder" */
        if (CALL(fn_GetFileInformationByHandleEx, GetFileInformationByHandleEx)(h, 1, standard, sizeof standard))
            is_dir = standard[21] != 0;
        else {                                            /* a device has no such answer */
            attributes = CALL(fn_GetFileAttributesW, GetFileAttributesW)(w);
            is_dir = attributes != 0xffffffffu && (attributes & FILE_ATTRIBUTE_DIRECTORY);
        }
    }
    /* In any folder, names such as CON and COM1 are devices, and reading one could wait forever. */
    if (!is_dir && CALL(fn_GetFileType, GetFileType)(h) == 2) { CALL(fn_CloseHandle, CloseHandle)(h); return -EACCES; }
    if ((flags & O_TRUNC) && was_there && !is_dir && !(flags & O_PATH)) {
        i64 r = set_length(iat, h, 0, appends || !(flags & O_ACCMODE));
        if (r < 0) { CALL(fn_CloseHandle, CloseHandle)(h); return r; }
    }
    *out = h;
    *out_dir = is_dir;
    return 0;
}

/* Gives the open file a descriptor. The caller holds `lock` for itself alone. */
static i64 keep_open(void **iat, struct state *st, HANDLE h, int is_dir, u64 flags, const wchar *w, i64 len) {
    i64 fd = new_fd(st, h, is_dir ? K_DIR : K_FILE, (u32)flags);
    if (fd < 0) { CALL(fn_CloseHandle, CloseHandle)(h); return fd; }
    if (is_dir) {
        /* The listing buffer, then the directory's path for openat and friends. */
        u8 *d = CALL(fn_VirtualAlloc, VirtualAlloc)(0, DIR_BUFFER + PATH_UNITS * 2, 0x3000, 4);
        if (!d) { CALL(fn_CloseHandle, CloseHandle)(h); st->fds[fd].kind = K_FREE; return -ENOMEM; }
        wchar *keep = (wchar *)(d + DIR_BUFFER);
        for (i64 i = 0; i <= len; i++) keep[i] = w[i];
        st->fds[fd].dir = d;
    }
    return fd;
}

/* Opens what the pack has under `w`, or says NOT_MINE: then the disk is asked. A file of the pack is read where it is
   mapped, and no open for writing reaches it. The caller holds `lock` for itself alone. */
static i64 pack_open(void **iat, struct state *st, const wchar *w, i64 len, u64 flags) {
    i64 node = pack_find(iat, st, w);
    struct node e;
    if (node < 0 || !pack_entry(st, (u64)node, &e)) return NOT_MINE;
    if ((flags & O_CREAT) && (flags & O_EXCL)) return -EEXIST;
    if ((flags & O_ACCMODE) != 0 || (flags & O_TRUNC)) return e.kind ? -EISDIR : -EROFS;
    if (e.kind == 0) {
        if (flags & O_DIRECTORY) return -ENOTDIR;
        i64 fd = new_fd(st, 0, K_MEMORY, (u32)flags);
        if (fd >= 0) {
            st->fds[fd].dir = (u8 *)st->pack + e.first;
            st->fds[fd].dir_used = (u32)e.length;
            st->fds[fd].datagrams = 1;                    /* mapped: not to be freed */
        }
        return fd;
    }
    /* A folder: its names in the pack, then those that a step wrote into the folder of the disk, if there is one. */
    HANDLE h = CALL(fn_CreateFileW, CreateFileW)(w, GENERIC_READ, FILE_SHARE_ALL, 0, 3, FILE_FLAG_BACKUP_SEMANTICS, 0);
    if (h == INVALID_HANDLE) {
        /* Only a folder that the disk lacks has the pack's names alone: one that it holds back would lose its own. */
        u32 why = CALL(fn_GetLastError, GetLastError)();
        if (why != 2 && why != 3) return errno_of(why);
        h = 0;
    }
    i64 fd = keep_open(iat, st, h, 1, flags, w, len);
    if (fd >= 0) st->fds[fd].datagrams = (u32)node + 1;
    return fd;
}

/* The whole of an open, for a caller that holds `lock` for itself alone. */
static i64 do_open(void **iat, struct state *st, i64 dirfd, const char *path, u64 flags) {
    i64 error;
    const wchar *base = dir_base(st, dirfd, &error);
    if (error) return error;
    wchar *w = st->path_a;
    i64 len = win_path(iat, path, base, w);
    if (len < 0) return len;
    HANDLE h;
    int is_dir;
    i64 r = pack_open(iat, st, w, len, flags);
    if (r != NOT_MINE) return r;
    r = open_path(iat, w, flags, &h, &is_dir);
    return r < 0 ? r : keep_open(iat, st, h, is_dir, flags, w, len);
}

typedef i32 (API *fn_SetNamedPipeHandleState)(HANDLE, u32 *, u32 *, u32 *);

/* Whether a pipe's reads and writes wait. Windows keeps it with the pipe's end, as Linux does with the file, so the
   copies of a descriptor share it. A device that isn't a pipe stays as it is. */
static i64 pipe_waits(void **iat, struct fd *f, u32 flags) {
    u32 mode = (flags & O_NONBLOCK) != 0;               /* PIPE_NOWAIT */
    if (!f->device) {
        fn_SetNamedPipeHandleState set = (fn_SetNamedPipeHandleState)of_kernel(iat, "SetNamedPipeHandleState");
        if (!set(f->handle, &mode, 0, 0)) return errno_of(CALL(fn_GetLastError, GetLastError)());
    }
    f->flags = (f->flags & ~(u32)O_NONBLOCK) | (flags & O_NONBLOCK);
    return 0;
}

typedef i32 (API *fn_closesocket)(HANDLE);
static void close_socket(struct state *st, HANDLE s);

static i64 do_close(void **iat, struct state *st, i64 fd) {
    fd = (i32)fd;
    struct fd *f = fd_of(st, fd);
    if (!f) return -EBADF;
    void *held = &st->fd_locks[f->lock];
    CALL(fn_SRWLock, AcquireSRWLockExclusive)(held);      /* until no other thread reads through it */
    if (f->kind == K_SOCKET) close_socket(st, f->handle);
    else if (fd > 2 && f->handle) CALL(fn_CloseHandle, CloseHandle)(f->handle);
    if (f->dir && !(f->kind == K_MEMORY && f->datagrams)) CALL(fn_VirtualFree, VirtualFree)(f->dir, 0, 0x8000);
    zero(f, sizeof *f);
    CALL(fn_SRWLock, ReleaseSRWLockExclusive)(held);
    return 0;
}

/* lseek in a file of the pack, whose position is kept here: it has no handle. */
static i64 seek_packed(struct fd *f, i64 offset, i64 whence) {
    i64 from = whence == 1 ? (i64)f->dir_at : whence == 2 ? (i64)f->dir_used : 0;
    if (whence < 0 || whence > 2 || offset < -from || offset > 0xffffffffll - from) return -EINVAL;
    f->dir_at = (u32)(from + offset);
    return from + offset;
}

static i64 do_read(void **iat, struct fd *f, u8 *buf, u64 len, i64 offset) {
    if (f->kind == K_NULL) return 0;
    if (f->kind == K_DIR) return -EISDIR;
    if (offset >= 0 && f->kind != K_FILE && f->kind != K_MEMORY) return -ESPIPE;
    if (f->kind == K_MEMORY) {
        u64 at = offset >= 0 ? (u64)offset : f->dir_at;
        u64 n = at >= f->dir_used ? 0 : f->dir_used - at;
        if (n > len) n = len;
        for (u64 i = 0; i < n; i++) buf[i] = f->dir[at + i];
        if (offset < 0) f->dir_at += (u32)n;
        return (i64)n;
    }
    if (len > 0x7fffffff) len = 0x7fffffff;
    i64 saved = 0;
    if (offset >= 0) {
        if (!CALL(fn_SetFilePointerEx, SetFilePointerEx)(f->handle, 0, &saved, 1)) return -ESPIPE;
        CALL(fn_SetFilePointerEx, SetFilePointerEx)(f->handle, offset, 0, 0);
    }
    u32 got = 0;
    i32 ok = CALL(fn_ReadFile, ReadFile)(f->handle, buf, (u32)len, &got, 0);
    u32 e = ok ? 0 : CALL(fn_GetLastError, GetLastError)();
    if (offset >= 0) CALL(fn_SetFilePointerEx, SetFilePointerEx)(f->handle, saved, 0, 0);
    /* 232: an empty pipe that doesn't wait. */
    if (!ok) return (e == 109 || e == 38) ? 0 : e == 232 ? -EAGAIN : e == 5 ? -EBADF : errno_of(e);   /* a closed pipe or the end; no right */
    return got;
}

typedef i32 (API *fn_ReadConsoleW)(HANDLE, wchar *, u32, u32 *, void *);

/* What is typed, as UTF-8. ReadFile gives a zero for each letter that isn't ASCII, whatever the code page. What the
   caller has no room for waits in `typed`. */
static NOINLINE i64 console_read(void **iat, struct state *st, HANDLE h, u8 *buf, u64 len) {
    if (!len) return 0;
    for (;;) {
        CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->lock);
        u64 n = st->typed_end - st->typed_at;
        if (n > len) n = len;
        for (u64 i = 0; i < n; i++) buf[i] = st->typed[st->typed_at + i];
        st->typed_at += (u32)n;
        CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->lock);
        if (n) return (i64)n;
        fn_ReadConsoleW read = (fn_ReadConsoleW)CALL(fn_GetProcAddress, GetProcAddress)(
            CALL(fn_LoadLibraryA, LoadLibraryA)("kernel32.dll"), "ReadConsoleW");
        wchar units[1002];
        u32 got = 0, more = 0;
        if (!read(h, units, 1000, &got, 0)) return errno_of(CALL(fn_GetLastError, GetLastError)());
        if (got && units[got - 1] >= 0xd800 && units[got - 1] < 0xdc00 && read(h, units + got, 1, &more, 0)) got += more;
        if (!got || units[0] == 26) return 0;           /* Ctrl+Z at the start of a line ends the input */
        CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->lock);
        i32 bytes = CALL(fn_WideCharToMultiByte, WideCharToMultiByte)(65001, 0, units, (i32)got, (char *)st->typed, 4096, 0, 0);
        st->typed_at = 0;
        st->typed_end = bytes > 0 ? (u32)bytes : 0;
        CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->lock);
    }
}

static i64 do_write(void **iat, struct fd *f, const u8 *buf, u64 len, i64 offset) {
    if (f->kind == K_NULL) return f->flags & O_ACCMODE ? (i64)len : -EBADF;
    if (f->kind == K_DIR) return -EISDIR;
    if (f->kind == K_MEMORY) return -EBADF;
    if (offset >= 0 && f->kind != K_FILE) return -ESPIPE;
    i64 saved = 0;
    if (offset >= 0) {
        if (!CALL(fn_SetFilePointerEx, SetFilePointerEx)(f->handle, 0, &saved, 1)) return -ESPIPE;
        CALL(fn_SetFilePointerEx, SetFilePointerEx)(f->handle, offset, 0, 0);
    }
    u64 done = 0, most = 0x7fffffff;
    i64 result = 0;
    while (done < len) {
        u32 part = len - done > most ? (u32)most : (u32)(len - done);
        u32 put = 0;
        if (!CALL(fn_WriteFile, WriteFile)(f->handle, buf + done, part, &put, 0)) {
            u32 e = CALL(fn_GetLastError, GetLastError)();
            result = e == 5 ? -EBADF : errno_of(e);      /* 5: the descriptor isn't open for writing */
            break;
        }
        done += put;
        if (put) continue;
        /* A pipe that doesn't wait takes all of a write or none of it. Linux takes a part of a long one. */
        if (f->kind == K_PIPE) {
            if (part > 4096) { most = part / 2; continue; }
            result = -EAGAIN;
        }
        break;
    }
    if (offset >= 0) CALL(fn_SetFilePointerEx, SetFilePointerEx)(f->handle, saved, 0, 0);
    return done ? (i64)done : result;
}

struct iovec { u8 *base; u64 len; };

/* A short writev to a pipe is one write, so that threads' lines don't mix. */
static i64 pipe_vector(void **iat, struct fd *f, struct iovec *v, i64 count);


static i64 do_vector(void **iat, struct fd *f, struct iovec *v, i64 count, i64 offset, int writing) {
    i64 total = 0;
    for (i64 i = 0; i < count; i++) {
        i64 r = writing ? do_write(iat, f, v[i].base, v[i].len, offset)
                        : do_read(iat, f, v[i].base, v[i].len, offset);
        if (r < 0) return total ? total : r;
        total += r;
        if (offset >= 0) offset += r;
        if ((u64)r < v[i].len) break;
    }
    return total;
}

/* ------------------------------------------------------------------ metadata */
struct by_handle {
    u32 attributes;
    u64 created, accessed, written;     /* FILETIME, as two u32 each; read below */
    u32 volume, size_high, size_low, links, index_high, index_low;
};

/* BY_HANDLE_FILE_INFORMATION, read by offset to avoid padding questions. */
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u64 rd64(const u8 *p) { return rd32(p) | (u64)rd32(p + 4) << 32; }
static void wr16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static void wr32(u8 *p, u32 v) { wr16(p, v); wr16(p + 2, v >> 16); }
static void wr64(u8 *p, u64 v) { wr32(p, (u32)v); wr32(p + 4, (u32)(v >> 32)); }

#define UNIX_EPOCH 116444736000000000ull

struct meta { u64 dev, ino, nlink, size, atime, mtime, ctime, btime; u32 mode; };

static i64 meta_of(void **iat, struct fd *f, struct meta *m) {
    zero(m, sizeof *m);
    if (f->datagrams && (f->kind == K_MEMORY || f->kind == K_DIR)) {    /* of the pack */
        m->dev = 0x5041434b;
        m->nlink = 1;
        m->atime = m->mtime = m->ctime = m->btime = UNIX_EPOCH;
        m->ino = f->kind == K_DIR ? f->datagrams : (u64)f->dir;
        m->mode = f->kind == K_DIR ? 0040755 : 0100644;
        m->size = f->kind == K_DIR ? 0 : f->dir_used;
        return 0;
    }
    if (f->kind != K_FILE && f->kind != K_DIR) {
        m->mode = f->kind == K_CONSOLE || f->kind == K_NULL || f->device ? 0020620 : f->kind == K_SOCKET ? 0140777
                : f->kind == K_MEMORY ? 0100444 : 0010600;
        m->size = f->kind == K_MEMORY ? f->dir_used : 0;
        m->nlink = 1;
        return 0;
    }
    u8 info[52];
    if (!CALL(fn_GetFileInformationByHandle, GetFileInformationByHandle)(f->handle, info))
        return errno_of(CALL(fn_GetLastError, GetLastError)());
    u32 attributes = rd32(info);
    m->btime = rd64(info + 4);
    m->atime = rd64(info + 12);
    m->mtime = rd64(info + 20);
    m->ctime = m->mtime;
    m->dev = rd32(info + 28);
    m->size = (u64)rd32(info + 32) << 32 | rd32(info + 36);
    m->nlink = rd32(info + 40);
    m->ino = (u64)rd32(info + 44) << 32 | rd32(info + 48);
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) m->mode = 0040755;
    else m->mode = (attributes & FILE_ATTRIBUTE_READONLY) ? 0100444 : 0100644;
    return 0;
}

static void split_time(u64 filetime, i64 *sec, u32 *nsec) {
    if (filetime < UNIX_EPOCH) { *sec = 0; *nsec = 0; return; }
    u64 t = filetime - UNIX_EPOCH;
    *sec = (i64)(t / 10000000);
    *nsec = (u32)(t % 10000000) * 100;
}

static void fill_stat(u8 *out, struct meta *m) {
    zero(out, 144);
    wr64(out + 0, m->dev);
    wr64(out + 8, m->ino);
    wr64(out + 16, m->nlink);
    wr32(out + 24, m->mode);
    wr64(out + 48, m->size);
    wr64(out + 56, 4096);
    wr64(out + 64, (m->size + 511) / 512);
    i64 s; u32 ns;
    split_time(m->atime, &s, &ns); wr64(out + 72, (u64)s); wr64(out + 80, ns);
    split_time(m->mtime, &s, &ns); wr64(out + 88, (u64)s); wr64(out + 96, ns);
    split_time(m->ctime, &s, &ns); wr64(out + 104, (u64)s); wr64(out + 112, ns);
}

static void fill_statx(u8 *out, struct meta *m) {
    zero(out, 256);
    wr32(out + 0, 0xfff);               /* STATX_BASIC_STATS | STATX_BTIME */
    wr32(out + 4, 4096);
    wr32(out + 16, (u32)m->nlink);
    wr16(out + 28, m->mode);
    wr64(out + 32, m->ino);
    wr64(out + 40, m->size);
    wr64(out + 48, (m->size + 511) / 512);
    i64 s; u32 ns;
    split_time(m->atime, &s, &ns); wr64(out + 64, (u64)s); wr32(out + 72, ns);
    split_time(m->btime, &s, &ns); wr64(out + 80, (u64)s); wr32(out + 88, ns);
    split_time(m->ctime, &s, &ns); wr64(out + 96, (u64)s); wr32(out + 104, ns);
    split_time(m->mtime, &s, &ns); wr64(out + 112, (u64)s); wr32(out + 120, ns);
    wr32(out + 136, (u32)(m->dev >> 8));
    wr32(out + 140, (u32)(m->dev & 0xff));
}

/* Metadata of the path in `w`. Uses no state. */
/* What stat says of an entry of the pack. A file's number is where its bytes are, as of its open file. */
static void pack_meta(struct state *st, u64 node, const struct node *e, struct meta *m) {
    zero(m, sizeof *m);
    m->dev = 0x5041434b;
    m->nlink = 1;
    m->atime = m->mtime = m->ctime = m->btime = UNIX_EPOCH;
    m->ino = e->kind ? node + 1 : (u64)(st->pack + e->first);
    m->mode = e->kind ? 0040755 : 0100644;
    m->size = e->kind ? 0 : e->length;
}

static i64 meta_path(void **iat, struct state *st, const wchar *w, u64 flags, struct meta *m) {
    i64 node = pack_find(iat, st, w);
    struct node e;
    if (node >= 0 && pack_entry(st, (u64)node, &e)) {
        pack_meta(st, (u64)node, &e, m);
        return 0;
    }
    int may_be_link = (flags & 0x100) && is_link_at(iat, w);   /* AT_SYMLINK_NOFOLLOW */
    HANDLE h = CALL(fn_CreateFileW, CreateFileW)(w, FILE_READ_ATTRIBUTES, FILE_SHARE_ALL, 0, 3,
                                                 FILE_FLAG_BACKUP_SEMANTICS | (may_be_link ? FILE_FLAG_OPEN_REPARSE_POINT : 0), 0);
    if (h == INVALID_HANDLE) return path_errno(iat, w, CALL(fn_GetLastError, GetLastError)());
    struct fd tmp;
    zero(&tmp, sizeof tmp);
    tmp.handle = h;
    tmp.kind = K_FILE;
    i64 r = meta_of(iat, &tmp, m);
    if (r == 0 && may_be_link && is_link(iat, h)) m->mode = 0120777;
    CALL(fn_CloseHandle, CloseHandle)(h);
    return r;
}

/* /dev/null is NUL here, which no folder holds: a character device that anyone reads and writes. */
static int null_meta(const char *path, struct meta *m) {
    if (!path || !same_text(path, "/dev/null")) return 0;
    zero(m, sizeof *m);
    m->mode = 0020666;
    m->nlink = 1;
    return 1;
}

/* Metadata of a path, relative to dirfd; or of dirfd itself with an empty path. */
static i64 meta_at(void **iat, struct state *st, i64 dirfd, const char *path, u64 flags, struct meta *m) {
    if ((flags & AT_EMPTY_PATH) && path && path[0] == 0) {
        struct fd *f = fd_of(st, dirfd);
        if (!f) return -EBADF;
        return meta_of(iat, f, m);
    }
    if (null_meta(path, m)) return 0;
    i64 error;
    const wchar *base = dir_base(st, dirfd, &error);
    if (error) return error;
    i64 len = win_path(iat, path, base, st->path_a);
    if (len < 0) return len;
    return meta_path(iat, st, st->path_a, flags, m);
}

typedef i32 (API *fn_SetFileInformationByHandle)(HANDLE, i32, const void *, u32);

/* Removes a read-only file or folder, which DeleteFileW and RemoveDirectoryW don't. Linux asks only the folder for leave
   to remove a name, never the file, and std's programs make files read-only and remove them. Returns 0 or an errno. */
static i64 delete_read_only(void **iat, const wchar *path) {
    fn_SetFileInformationByHandle set = (fn_SetFileInformationByHandle)of_kernel(iat, "SetFileInformationByHandle");
    u32 how = 1 | 2 | 0x10;         /* delete, with POSIX semantics, though it is read-only */
    if (!set) return -EACCES;
    HANDLE h = CALL(fn_CreateFileW, CreateFileW)(path, 0x00010000 /* DELETE */, FILE_SHARE_ALL, 0, 3,
                                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, 0);
    if (h == INVALID_HANDLE) return errno_of(CALL(fn_GetLastError, GetLastError)());
    i64 r = set(h, 21 /* FileDispositionInfoEx */, &how, sizeof how) ? 0 : errno_of(CALL(fn_GetLastError, GetLastError)());
    CALL(fn_CloseHandle, CloseHandle)(h);
    return r;
}

/* MoveFileExW doesn't replace a file that somebody holds open, which Linux does. This renames `path_a` over the file
   `path_b` as POSIX does: the name goes to the new file, and who holds the old one open keeps it. It does nothing if one
   of them holds it against deleting, or if either name is a folder. Returns whether it renamed. */
/* Where MoveFileExW refuses: over a read-only or open file, and over an empty folder. Returns 0, or why not: a
   positive number of Windows'. */
static u32 rename_over(struct state *st, void **iat) {
    u32 from = CALL(fn_GetFileAttributesW, GetFileAttributesW)(st->path_a);
    u32 to = CALL(fn_GetFileAttributesW, GetFileAttributesW)(st->path_b);
    if (from == 0xffffffff || to == 0xffffffff) return 5;       /* 5: what MoveFileExW said */
    HANDLE kernel = CALL(fn_LoadLibraryA, LoadLibraryA)("kernel32.dll");
    fn_SetFileInformationByHandle set =
        (fn_SetFileInformationByHandle)CALL(fn_GetProcAddress, GetProcAddress)(kernel, "SetFileInformationByHandle");
    if (!set) return 5;
    /* FILE_RENAME_INFO: flags, a handle that stays 0, the name's length in bytes, the name. */
    u8 *info = (u8 *)st->renaming;
    u32 units = 0;
    for (; st->path_b[units]; units++) ((wchar *)(info + 20))[units] = st->path_b[units];
    ((wchar *)(info + 20))[units] = 0;
    *(u32 *)info = 1 | 2;                               /* replace if it exists, with POSIX semantics */
    if (to & 1) *(u32 *)info |= 0x40;                   /* though it is read-only, as Linux' rename does */
    *(u64 *)(info + 8) = 0;
    *(u32 *)(info + 16) = units * 2;
    HANDLE h = CALL(fn_CreateFileW, CreateFileW)(st->path_a, 0x00010000 /* DELETE */, FILE_SHARE_ALL, 0, 3,
                                                 FILE_FLAG_BACKUP_SEMANTICS | 0x00200000 /* not through a link */, 0);
    if (h == (HANDLE)-1) return 5;
    u32 why = set(h, 22 /* FileRenameInfoEx */, info, 24 + units * 2) ? 0 : CALL(fn_GetLastError, GetLastError)();
    CALL(fn_CloseHandle, CloseHandle)(h);
    return why;
}
/* Linux' rename puts a folder over an empty folder and a file over a file, and nothing over the other kind. MoveFileExW
   may put a folder over a file, which is then gone, so the two are looked at first. Returns 0 if they may move. */
static i64 same_kind(void **iat, struct state *st) {
    u32 from = CALL(fn_GetFileAttributesW, GetFileAttributesW)(st->path_a);
    if (from == 0xffffffffu) return 0;                    /* the move says why */
    u32 to = CALL(fn_GetFileAttributesW, GetFileAttributesW)(st->path_b);
    if (to == 0xffffffffu) return 0;
    if ((from & 0x10) && !(to & 0x10)) return -ENOTDIR;
    if (!(from & 0x10) && (to & 0x10)) return -EISDIR;
    return 0;
}

/* The errno of a move that failed, which either name may be the cause of. */
static i64 rename_errno(void **iat, struct state *st, u32 e) {
    int from = CALL(fn_GetFileAttributesW, GetFileAttributesW)(st->path_a) == 0xffffffffu;
    const wchar *path = from ? st->path_a : st->path_b;
    /* Of a name that leads through a file, ReFS says ERROR_INVALID_PARAMETER where NTFS says ERROR_PATH_NOT_FOUND. */
    if (e == 87 && path_errno(iat, path, 3) == -ENOTDIR) return -ENOTDIR;
    return path_errno(iat, path, e);
}

typedef void (API *fn_GetSystemTimePreciseAsFileTime)(u64 *);

static HANDLE open_attributes(void **iat, const wchar *path) {
    return CALL(fn_CreateFileW, CreateFileW)(path, FILE_READ_ATTRIBUTES | 0x100, FILE_SHARE_ALL, 0, 3,
                                             FILE_FLAG_BACKUP_SEMANTICS, 0);
}

/* Sets a file's access and write times from Linux's two timespecs, or without them, whether it's read-only from
   `mode`. */
static i64 change_attributes(void **iat, HANDLE h, const i64 *times, u32 mode) {
    HANDLE kernel = CALL(fn_LoadLibraryA, LoadLibraryA)("kernel32.dll");
    fn_SetFileInformationByHandle set =
        (fn_SetFileInformationByHandle)CALL(fn_GetProcAddress, GetProcAddress)(kernel, "SetFileInformationByHandle");
    if (!set) return -ENOSYS;
    /* FILE_BASIC_INFO: created, accessed, written, changed, attributes; 0 leaves one as it is. */
    u64 info[5] = {0, 0, 0, 0, 0};
    if (times) {
        for (u32 i = 0; i < 2; i++) {
            i64 seconds = times[2 * i], nanos = times[2 * i + 1];
            if (nanos == 0x3ffffffe) continue;          /* UTIME_OMIT */
            if (nanos == 0x3fffffff) CALL(fn_GetSystemTimePreciseAsFileTime, GetSystemTimePreciseAsFileTime)(&info[1 + i]);
            else info[1 + i] = (u64)(seconds * 10000000 + nanos / 100) + UNIX_EPOCH;
        }
    } else {
        u8 now[52];
        if (!CALL(fn_GetFileInformationByHandle, GetFileInformationByHandle)(h, now))
            return errno_of(CALL(fn_GetLastError, GetLastError)());
        u32 attributes = rd32(now);
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) return 0;
        attributes = mode & 0222 ? attributes & ~FILE_ATTRIBUTE_READONLY : attributes | FILE_ATTRIBUTE_READONLY;
        info[4] = attributes ? attributes : 0x80;       /* FILE_ATTRIBUTE_NORMAL */
    }
    return set(h, 0, info, 40) ? 0 : errno_of(CALL(fn_GetLastError, GetLastError)());
}

/* ------------------------------------------------------------------ directories */
/* getdents64 from FILE_ID_BOTH_DIR_INFO (class 10). Entries that don't fit stay for the next call. */
static i64 do_getdents(void **iat, struct state *st, struct fd *f, u8 *out, u64 size) {
    if (f->kind != K_DIR || !f->dir) return -ENOTDIR;
    u64 put = 0;
    if (f->datagrams) {                                 /* a folder of the pack: its names come first */
        struct node folder, c;
        if (!pack_entry(st, f->datagrams - 1, &folder)) return -EIO;
        while (f->packed < folder.length && pack_entry(st, folder.first + f->packed, &c)) {
            u64 n = c.name_length, reclen = (19 + n + 1 + 7) & ~7ull;
            if (put + reclen > size) return put ? (i64)put : -EINVAL;
            u8 *d = out + put;
            zero(d, reclen);
            wr64(d, folder.first + f->packed + 1);
            wr64(d + 8, put + reclen);
            wr16(d + 16, (u32)reclen);
            d[18] = c.kind ? 4 : 8;                     /* DT_DIR, DT_REG */
            for (u64 i = 0; i < n; i++) d[19 + i] = c.name[i];
            put += reclen;
            f->packed++;
        }
        if (put || !f->handle) return (i64)put;
    }
    for (;;) {
        if (f->dir_at >= f->dir_used) {
            if (f->dir_done) break;
            zero(f->dir, DIR_BUFFER);
            i32 restart = f->dir_used == 0 && f->dir_at == 0;
            if (!CALL(fn_GetFileInformationByHandleEx, GetFileInformationByHandleEx)(
                    f->handle, restart ? 11 : 10, f->dir, DIR_BUFFER)) {
                u32 e = CALL(fn_GetLastError, GetLastError)();
                if (e == 18) { f->dir_done = 1; break; }      /* ERROR_NO_MORE_FILES */
                return put ? (i64)put : errno_of(e);
            }
            f->dir_used = DIR_BUFFER;
            f->dir_at = 0;
        }
        u8 *e = f->dir + f->dir_at;
        u32 next = rd32(e);
        u32 attributes = rd32(e + 56);
        u32 units_of_name = rd32(e + 60);
        u64 file_id = rd64(e + 96);
        const wchar *name = (const wchar *)(e + 104);
        char utf8[1024];
        i64 n = name_bytes(name, units_of_name / 2, utf8, sizeof utf8 - 1);
        if (n < 0) n = 0;
        if (f->datagrams && pack_child(st, f->datagrams - 1, (const u8 *)utf8, (u64)n) >= 0) {   /* given already */
            if (next == 0) f->dir_at = f->dir_used;
            else f->dir_at += next;
            continue;
        }
        u64 reclen = (19 + (u64)n + 1 + 7) & ~7ull;
        if (put + reclen > size) {
            if (put == 0) return -EINVAL;
            break;
        }
        u8 *d = out + put;
        zero(d, reclen);
        wr64(d, file_id ? file_id : 1);
        wr64(d + 8, put + reclen);
        wr16(d + 16, (u32)reclen);
        /* A reparse point has its tag where others have the size of their extended attributes. A link isn't a folder, or what
           deletes a folder with all in it would go on where the link leads. */
        d[18] = leads_on(attributes, rd32(e + 64)) ? 10 : (attributes & FILE_ATTRIBUTE_DIRECTORY) ? 4 : 8;   /* DT_LNK, DT_DIR, DT_REG */
        for (i64 i = 0; i < n; i++) d[19 + i] = (u8)utf8[i];
        put += reclen;
        if (next == 0) f->dir_at = f->dir_used;
        else f->dir_at += next;
    }
    return (i64)put;
}

static i64 pipe_vector(void **iat, struct fd *f, struct iovec *v, i64 count) {
    u8 whole[4096];
    u64 total = 0, at = 0;
    for (i64 i = 0; i < count; i++) total += v[i].len;
    if (total > sizeof whole) return do_vector(iat, f, v, count, -1, 1);
    for (i64 i = 0; i < count; i++) for (u64 k = 0; k < v[i].len; k++) whole[at++] = v[i].base[k];
    return do_write(iat, f, whole, at, -1);
}

/* ------------------------------------------------------------------ sockets */
/* Winsock, loaded when a program makes its first socket. A socket's calls run without the lock, as they may block. */
enum {
    N_WSASocketW, N_bind, N_listen, N_accept, N_connect, N_send, N_recv, N_sendto, N_recvfrom, N_shutdown,
    N_getsockname, N_getpeername, N_getsockopt, N_setsockopt, N_ioctlsocket, N_WSAPoll, N_closesocket,
    N_WSAGetLastError, N_WSADuplicateSocketW, N_WSAIoctl, N_SetHandleInformation, N_COUNT
};

typedef i32 (API *fn_WSAStartup)(u32, void *);
typedef HANDLE (API *fn_WSASocketW)(i32, i32, i32, void *, u32, u32);
typedef i32 (API *fn_with_address)(HANDLE, const void *, i32);
typedef i32 (API *fn_listen)(HANDLE, i32);
typedef HANDLE (API *fn_accept)(HANDLE, void *, i32 *);
typedef i32 (API *fn_transfer)(HANDLE, void *, i32, i32);
typedef i32 (API *fn_sendto)(HANDLE, const void *, i32, i32, const void *, i32);
typedef i32 (API *fn_recvfrom)(HANDLE, void *, i32, i32, void *, i32 *);
typedef i32 (API *fn_name)(HANDLE, void *, i32 *);
typedef i32 (API *fn_getsockopt)(HANDLE, i32, i32, void *, i32 *);
typedef i32 (API *fn_setsockopt)(HANDLE, i32, i32, const void *, i32);
typedef i32 (API *fn_ioctlsocket)(HANDLE, i32, u32 *);
typedef i32 (API *fn_WSAPoll)(void *, u32, i32);
typedef i32 (API *fn_WSADuplicateSocketW)(HANDLE, u32, void *);
typedef i32 (API *fn_WSAIoctl)(HANDLE, u32, const void *, u32, void *, u32, u32 *, void *, void *);
typedef i32 (API *fn_SetHandleInformation)(HANDLE, u32, u32);
typedef u32 (API *fn_GetNetworkParams)(void *, u32 *);
typedef void (API *fn_Sleep)(u32);

#define NET(type, name) ((type)(st->net[N_##name]))
#define WSAEWOULDBLOCK 10035
#define WSAEMSGSIZE 10040
#define SOCK_NONBLOCK 0x800

static i64 net_error(u32 e) {
    switch (e) {
    case 10004: return -4;   case 10009: return -9;   case 10013: return -13;  case 10014: return -14;
    case 10022: return -22;  case 10024: return -24;  case 10035: return -11;  case 10036: return -115;
    case 10037: return -114; case 10038: return -88;  case 10039: return -89;  case 10040: return -90;
    case 10041: return -91;  case 10042: return -92;  case 10043: return -93;  case 10044: return -94;
    case 10045: return -95;  case 10046: return -96;  case 10047: return -97;  case 10048: return -98;
    case 10049: return -99;  case 10050: return -100; case 10051: return -101; case 10052: return -102;
    case 10053: return -103; case 10054: return -104; case 10055: return -105; case 10056: return -106;
    case 10057: return -107; case 10058: return -32;  case 10060: return -110; case 10061: return -111;
    case 10064: return -112; case 10065: return -113;
    default: return -EIO;
    }
}

static i64 net_failed(struct state *st) { return net_error(NET(fn_GetLastError, WSAGetLastError)()); }

/* Under the lock. */
static i64 net_start(void **iat, struct state *st) {
    if (st->net[N_COUNT - 1]) return 0;
    HANDLE ws = CALL(fn_LoadLibraryA, LoadLibraryA)("ws2_32.dll");
    HANDLE kernel = CALL(fn_LoadLibraryA, LoadLibraryA)("kernel32.dll");
    if (!ws || !kernel) return -97;
    /* The names, in the order of the enum, each ended by a zero. */
    const char *name = "WSASocketW\0bind\0listen\0accept\0connect\0send\0recv\0sendto\0recvfrom\0shutdown\0"
                       "getsockname\0getpeername\0getsockopt\0setsockopt\0ioctlsocket\0WSAPoll\0closesocket\0"
                       "WSAGetLastError\0WSADuplicateSocketW\0WSAIoctl\0SetHandleInformation\0";
    fn_WSAStartup start = (fn_WSAStartup)CALL(fn_GetProcAddress, GetProcAddress)(ws, "WSAStartup");
    u8 data[512];
    if (!start || start(0x0202, data)) return -97;
    void *found[N_COUNT];
    for (u32 i = 0; i < N_COUNT; i++) {
        found[i] = CALL(fn_GetProcAddress, GetProcAddress)(i == N_COUNT - 1 ? kernel : ws, name);
        if (!found[i]) return -97;
        name += cstrlen(name) + 1;
    }
    for (u32 i = 0; i < N_COUNT; i++) st->net[i] = found[i];
    return 0;
}

/* Linux's AF_INET6 is 10, Windows' 23. The rest of an address is the same. */
static i64 address_in(const u8 *from, i64 size, u8 *to) {
    size = (i32)size;
    if (!from) return -14;
    if (size < 2 || size > 128) return -EINVAL;
    for (i64 i = 0; i < size; i++) to[i] = from[i];
    u32 family = to[0] | to[1] << 8;
    if (family == 10) wr16(to, 23);
    else if (family != 2 && family != 0) return -97;
    return 0;
}

static void address_out(u8 *from, i32 size, u8 *to, i32 *room) {
    if (!to || !room) return;
    if ((from[0] | from[1] << 8) == 23) wr16(from, 10);
    if (from[0] == 0) size = 0;                         /* a stream's peer: Linux gives no address */
    for (i32 i = 0; i < size && i < *room; i++) to[i] = from[i];
    *room = size;
}

static void set_blocking(struct state *st, HANDLE s, u32 nonblocking) {
    NET(fn_ioctlsocket, ioctlsocket)(s, (i32)0x8004667e, &nonblocking);
}

static i64 do_socket(void **iat, struct state *st, i64 family, i64 kind, i64 protocol) {
    family = (i32)family; kind = (i32)kind;
    if (family != 2 && family != 10) return -97;
    i64 r = net_start(iat, st);
    if (r < 0) return r;
    /* Overlapped, and not inherited by a program that this one starts. */
    HANDLE s = NET(fn_WSASocketW, WSASocketW)(family == 10 ? 23 : 2, (i32)(kind & 0xf), (i32)protocol, 0, 0, 0x81);
    if (s == (HANDLE)(i64)-1) return net_failed(st);
    u32 off = 0, got;
    /* As on Linux: an IPv6 socket takes IPv4 too, and a datagram that found no one is no error for the next receive. */
    if (family == 10) NET(fn_setsockopt, setsockopt)(s, 41, 27, &off, 4);
    if ((kind & 0xf) == 2) NET(fn_WSAIoctl, WSAIoctl)(s, 0x9800000c, &off, 4, 0, 0, &got, 0, 0);
    if (kind & SOCK_NONBLOCK) set_blocking(st, s, 1);
    r = new_fd(st, s, K_SOCKET, 2 | (u32)(kind & O_NONBLOCK));
    if (r < 0) { NET(fn_CloseHandle, closesocket)(s); return r; }
    st->fds[r].datagrams = (kind & 0xf) == 2;
    return r;
}

/* Linux's (level, option) as Windows' level << 16 | option, or 0. */
static u32 option_of(u32 level, u32 option) {
    switch (level << 8 | option) {
    case 0x102: return 0xffff0004; case 0x103: return 0xffff1008; case 0x104: return 0xffff1007;
    case 0x106: return 0xffff0020; case 0x107: return 0xffff1001; case 0x108: return 0xffff1002;
    case 0x109: return 0xffff0008; case 0x114: return 0xffff1006; case 0x115: return 0xffff1005;
    case 0x601: return 0x00060001; case 0x604: return 0x00060003; case 0x605: return 0x00060011;
    case 0x606: return 0x00060010;
    case 0x002: return 4; case 0x020: return 9; case 0x021: return 10; case 0x022: return 11;
    case 0x023: return 12; case 0x024: return 13;
    case 0x2910: return 0x00290004; case 0x2912: return 0x0029000a; case 0x2913: return 0x0029000b;
    case 0x2914: return 0x0029000c; case 0x2915: return 0x0029000d; case 0x291a: return 0x0029001b;
    default: return 0;
    }
}

static i64 do_setsockopt(struct state *st, struct fd *f, u32 level, u32 option, const u8 *value, i64 size) {
    u32 o = option_of(level, option);
    size = (i32)size;
    if (!o || !value) return o ? -14 : -92;
    /* On Windows, SO_REUSEADDR lets two programs listen at one address; what Linux means by it for a stream,
       to bind again soon after a close, Windows always allows. */
    if (o == 0xffff0004 && !f->datagrams) return 0;
    u32 millis;
    if (o == 0xffff1006 || o == 0xffff1005) {
        if (size < 16) return -EINVAL;
        u64 seconds = rd64(value), micros = rd64(value + 8);
        if (micros >= 1000000) return -33;
        u64 all = seconds > 2000000 ? 2000000000 : seconds * 1000 + (micros + 999) / 1000;
        millis = (u32)all;
        value = (const u8 *)&millis;
        size = 4;
    }
    /* Windows may read more than it is told the value has, and so past the end of the caller's memory. */
    if (size < 4) return -EINVAL;
    u8 whole[64];
    zero(whole, sizeof whole);
    if (size > 64) size = 64;
    for (i64 i = 0; i < size; i++) whole[i] = value[i];
    return NET(fn_setsockopt, setsockopt)(f->handle, (i32)(o >> 16), (i32)(o & 0xffff), whole, (i32)size) ? net_failed(st) : 0;
}

static i64 do_getsockopt(struct state *st, struct fd *f, u32 level, u32 option, u8 *value, i32 *room) {
    u32 o = option_of(level, option);
    if (!o || !value || !room) return o ? -14 : -92;
    u8 got[16];
    zero(got, 16);
    i32 size = 4;
    if (NET(fn_getsockopt, getsockopt)(f->handle, (i32)(o >> 16), (i32)(o & 0xffff), got, &size)) return net_failed(st);
    size = 4;
    u32 v = rd32(got);
    if (o == 0xffff1007) wr32(got, v ? (u32)-net_error(v) : 0);
    if (o == 0xffff1006 || o == 0xffff1005) {
        wr64(got, v / 1000);
        wr64(got + 8, (u64)(v % 1000) * 1000);
        size = 16;
    }
    for (i32 i = 0; i < size && i < *room; i++) value[i] = got[i];
    if (size < *room) *room = size;
    return 0;
}

#define POLL_MOST 1024

struct wsapoll { HANDLE socket; u16 events, revents; };

typedef i32 (API *fn_PeekNamedPipe)(HANDLE, void *, u32, u32 *, u32 *, u32 *);
typedef i32 (API *fn_QueryPerformance)(i64 *);

/* Milliseconds since some time in the past. */
static i64 now_millis(void **iat) {
    i64 count = 0, each = 1;
    ((fn_QueryPerformance)of_kernel(iat, "QueryPerformanceCounter"))(&count);
    ((fn_QueryPerformance)of_kernel(iat, "QueryPerformanceFrequency"))(&each);
    return count / each * 1000 + count % each * 1000 / each;
}

/* What poll says of the end that reads of a pipe: there are bytes, or the writer is gone. Another character device
   answers as a file does, and so does the end that writes: it is always said to take more. */
static u32 pipe_ready(void **iat, HANDLE pipe, u32 want) {
    u32 there = 0;
    fn_PeekNamedPipe peek = (fn_PeekNamedPipe)of_kernel(iat, "PeekNamedPipe");
    if (peek(pipe, 0, 0, 0, &there, 0)) return there ? want & 1 : 0;
    return CALL(fn_GetLastError, GetLastError)() == 109 ? 0x10 : want & 5;      /* 109: POLLHUP */
}

static i64 do_poll(void **iat, struct state *st, u8 *entries, u64 count, i64 timeout) {
    timeout = (i32)timeout;
    if (count > POLL_MOST) return -EINVAL;
    /* For Windows' poll of the sockets, and beside it the pipes to look into: Windows has no wait for both. */
    struct wsapoll few[16], *w = few;
    HANDLE few_pipes[16], *pipes = few_pipes;
    if (count > 16) {
        w = CALL(fn_VirtualAlloc, VirtualAlloc)(0, count * (sizeof(struct wsapoll) + sizeof(HANDLE)), 0x3000, 4);
        if (!w) return -ENOMEM;
        pipes = (HANDLE *)(w + count);
    }
    i64 files = 0;                                      /* what is ready whatever happens */
    u32 sockets = 0, looked = 0;
    CALL(fn_SRWLock, AcquireSRWLockShared)(&st->lock);
    for (u64 i = 0; i < count; i++) {
        u8 *e = entries + 8 * i;
        i32 fd = (i32)rd32(e);
        u32 want = e[4] | e[5] << 8, now = 0;
        struct fd *f = fd < 0 ? 0 : fd_of(st, fd);
        w[i].socket = (HANDLE)(i64)-1;
        w[i].events = w[i].revents = 0;
        pipes[i] = 0;
        if (f && f->kind == K_SOCKET) {
            w[i].socket = f->handle;
            w[i].events = (u16)((want & 1 ? 0x100 : 0) | (want & 4 ? 0x10 : 0));
            sockets++;
        } else if (f && f->kind == K_PIPE && !(f->flags & O_ACCMODE) && !f->device) {
            pipes[i] = f->handle;
            looked++;
        } else if (fd >= 0) {
            now = f ? want & 5 : 0x20;                  /* a file is always ready */
            if (now) files++;
        }
        wr16(e + 6, now);
    }
    CALL(fn_SRWLock, ReleaseSRWLockShared)(&st->lock);
    /* Without pipes, one wait as long as asked. With them, short ones, and another look after each. The look is taken
       without the lock: it waits for a read of the same end that another thread has begun. */
    i64 r = 0, ready, from = looked && timeout > 0 ? now_millis(iat) : 0;
    for (u32 slice = 1;; slice = slice < 16 ? slice * 2 : slice) {
        ready = files;
        for (u64 i = 0; looked && i < count; i++) {
            if (!pipes[i]) continue;
            u32 now = pipe_ready(iat, pipes[i], entries[8 * i + 4] | entries[8 * i + 5] << 8);
            wr16(entries + 8 * i + 6, now);
            if (now) ready++;
        }
        i64 left = ready ? 0 : timeout;
        if (looked && left) {
            i64 passed = timeout > 0 ? now_millis(iat) - from : 0;
            left = timeout < 0 || timeout - passed > slice ? slice : timeout - passed > 0 ? timeout - passed : 0;
        }
        if (sockets) {
            i32 n = NET(fn_WSAPoll, WSAPoll)(w, (u32)count, (i32)left);
            if (n < 0) { r = net_failed(st); break; }
            for (u64 i = 0; n > 0 && i < count; i++) {
                u32 got = w[i].revents, now = 0;
                if (w[i].socket == (HANDLE)(i64)-1 || !got) continue;
                if (got & 0x300) now |= 1;
                if (got & 0x10) now |= 4;
                if (got & 1) now |= 8;
                if (got & 2) now |= 0x10 | (w[i].events & 0x100 ? 1 : 0);   /* Linux says readable too at the end */
                if (got & 4) now |= 0x20;
                wr16(entries + 8 * i + 6, now);
                if (now) ready++;
            }
        } else if (left) {
            CALL(fn_Sleep, Sleep)(left < 0 ? 0xffffffffu : (u32)left);
        }
        if (ready || !looked || !left) break;
    }
    if (w != few) CALL(fn_VirtualFree, VirtualFree)(w, 0, 0x8000);
    return r < 0 ? r : ready;
}

/* The calls on a socket. `f` is a copy of its entry. */
static i64 socket_call(void **iat, struct state *st, i64 nr, i64 *a, struct fd *f) {
    u8 address[128];
    i32 size = 128;
    i64 r;
    zero(address, sizeof address);
    HANDLE s = f->handle;
    switch (nr) {
    case 42:                                            /* connect */
        if ((r = address_in((const u8 *)a[1], a[2], address)) < 0) return r;
        if (!NET(fn_with_address, connect)(s, address, (i32)a[2])) {
            /* With a peer, Linux does say that no one listens there, so the report that do_socket turned off comes back. */
            u32 on = 1, got;
            if (f->datagrams) NET(fn_WSAIoctl, WSAIoctl)(s, 0x9800000c, &on, 4, 0, 0, &got, 0, 0);
            return 0;
        }
        r = net_failed(st);
        return r == -EAGAIN ? -115 : r;
    case 43: case 288: {                                /* accept, accept4 */
        HANDLE t = NET(fn_accept, accept)(s, address, &size);
        if (t == (HANDLE)(i64)-1) return net_failed(st);
        u32 nonblocking = nr == 288 && (a[3] & SOCK_NONBLOCK);
        set_blocking(st, t, nonblocking);               /* Windows' takes this from the listener */
        NET(fn_SetHandleInformation, SetHandleInformation)(t, 1, 0);
        CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->lock);
        r = new_fd(st, t, K_SOCKET, 2 | (nonblocking ? O_NONBLOCK : 0));
        CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->lock);
        if (r < 0) { NET(fn_CloseHandle, closesocket)(t); return r; }
        address_out(address, size, (u8 *)a[1], (i32 *)a[2]);
        return r;
    }
    case 1: case 44: {                                  /* write, sendto */
        i32 length = (u64)a[2] > 0x7fffffff ? 0x7fffffff : (i32)a[2];
        i32 flags = nr == 44 ? (i32)(a[3] & 5) : 0;     /* MSG_OOB and MSG_DONTROUTE; there is no SIGPIPE */
        i32 n;
        if (nr == 44 && a[4]) {
            if ((r = address_in((const u8 *)a[4], a[5], address)) < 0) return r;
            n = NET(fn_sendto, sendto)(s, (const void *)a[1], length, flags, address, (i32)a[5]);
        } else {
            n = NET(fn_transfer, send)(s, (void *)a[1], length, flags);
        }
        if (n >= 0) return n;
        r = net_failed(st);
        /* A datagram without an address, on a socket without a peer. */
        if (f->datagrams) r = r == -107 ? -89 : r == -104 ? -111 : r;
        else if (r == -103) r = -EPIPE;                  /* the peer has closed */
        return r == -110 ? -EAGAIN : r;
    }
    case 0: case 45: {                                  /* read, recvfrom */
        i32 length = (u64)a[2] > 0x7fffffff ? 0x7fffffff : (i32)a[2];
        i32 flags = nr == 45 ? (i32)((a[3] & 3) | (a[3] & 0x100 ? 8 : 0)) : 0;
        if (nr == 45 && (a[3] & 0x40)) {                /* MSG_DONTWAIT */
            struct wsapoll w = {s, 0x100, 0};
            if (NET(fn_WSAPoll, WSAPoll)(&w, 1, 0) == 0) return -EAGAIN;
        }
        i32 n = NET(fn_recvfrom, recvfrom)(s, (void *)a[1], length, flags, address, &size);
        if (n < 0) {
            u32 e = NET(fn_GetLastError, WSAGetLastError)();
            if (e == WSAEMSGSIZE) n = length;           /* the rest of a long datagram is lost, as on Linux */
            else if (e == 10058) return 0;              /* reading was shut down */
            else if (e == 10060) return -EAGAIN;        /* SO_RCVTIMEO */
            else if (e == 10054 && f->datagrams) return -111;   /* no one listens at the peer */
            else if (e == 10022 && f->datagrams) {      /* Windows wants a local address first; Linux would wait for one */
                return -EAGAIN;
            } else return net_error(e);
        }
        if (nr == 45) address_out(address, size, (u8 *)a[4], (i32 *)a[5]);
        return n;
    }
    case 48:                                            /* shutdown */
        return NET(fn_listen, shutdown)(s, (i32)a[1]) ? net_failed(st) : 0;
    case 49:                                            /* bind */
        if ((r = address_in((const u8 *)a[1], a[2], address)) < 0) return r;
        if (!NET(fn_with_address, bind)(s, address, (i32)a[2])) return 0;
        r = net_failed(st);
        return r == -EACCES ? -98 : r;                  /* taken by a program that shares it with no one */
    case 50:                                            /* listen */
        return NET(fn_listen, listen)(s, (i32)a[1]) ? net_failed(st) : 0;
    case 51: case 52:                                   /* getsockname, getpeername */
        if (nr == 51 ? NET(fn_name, getsockname)(s, address, &size) : NET(fn_name, getpeername)(s, address, &size))
            return net_failed(st);
        address_out(address, size, (u8 *)a[1], (i32 *)a[2]);
        return 0;
    case 54:
        return do_setsockopt(st, f, (u32)a[1], (u32)a[2], (const u8 *)a[3], a[4]);
    case 55:
        return do_getsockopt(st, f, (u32)a[1], (u32)a[2], (u8 *)a[3], (i32 *)a[4]);
    }
    return -ENOSYS;
}

/* readv and writev on a socket: a datagram is one message, so the parts are sent together if they are short. */
static i64 socket_vector(void **iat, struct state *st, struct fd *f, struct iovec *v, i64 count, int writing) {
    u8 whole[4096];
    u64 total = 0;
    for (i64 i = 0; i < count; i++) total += v[i].len;
    if (writing && total <= sizeof whole) {
        u64 at = 0;
        for (i64 i = 0; i < count; i++) for (u64 k = 0; k < v[i].len; k++) whole[at++] = v[i].base[k];
        i64 a[6] = {0, (i64)whole, (i64)at, 0, 0, 0};
        return socket_call(iat, st, 1, a, f);
    }
    i64 done = 0;
    for (i64 i = 0; i < count; i++) {
        if (!v[i].len) continue;
        i64 a[6] = {0, (i64)v[i].base, (i64)v[i].len, 0, 0, 0};
        i64 r = socket_call(iat, st, writing ? 1 : 0, a, f);
        if (r < 0) return done ? done : r;
        done += r;
        if ((u64)r < v[i].len || !writing) break;
    }
    return done;
}

static i64 dup_socket(void **iat, struct state *st, HANDLE from, HANDLE *out) {
    u8 info[640];
    if (NET(fn_WSADuplicateSocketW, WSADuplicateSocketW)(from, CALL(fn_GetCurrentProcessId, GetCurrentProcessId)(), info))
        return net_failed(st);
    *out = NET(fn_WSASocketW, WSASocketW)(-1, -1, -1, info, 0, 0x81);
    return *out == (HANDLE)(i64)-1 ? net_failed(st) : 0;
}

/* A second descriptor of what `from` is: at `to`, which is closed first, or, with `to` < 0, at the first free one from
   `least` on. A folder keeps its listing and its path, and a file that lies in memory its bytes. The copy of such a
   file starts where the first one is, and moves on its own. The caller holds `lock` for itself alone. */
static i64 copy_fd(void **iat, struct state *st, i64 from, i64 to, i64 least) {
    struct fd copy = st->fds[from];
    if (to < 0) {
        for (to = least; to < MAX_FDS && st->fds[to].kind != K_FREE; to++) {}
        if (to == MAX_FDS) return -EMFILE;
    }
    if (copy.kind == K_SOCKET) {
        i64 r = dup_socket(iat, st, copy.handle, &copy.handle);
        if (r < 0) return r;
    } else if (copy.kind == K_NULL || !copy.handle) {
        copy.handle = 0;                        /* no handle, or the invalid one, which would copy as this process */
    } else {
        HANDLE self = CALL(fn_GetCurrentProcess, GetCurrentProcess)();
        if (!CALL(fn_DuplicateHandle, DuplicateHandle)(self, copy.handle, self, &copy.handle, 0, 0, 2))
            return errno_of(CALL(fn_GetLastError, GetLastError)());
    }
    if (copy.dir && !(copy.kind == K_MEMORY && copy.datagrams)) {     /* the pack's bytes stay where they are */
        u64 size = copy.kind == K_DIR ? DIR_BUFFER + PATH_UNITS * 2 : (u64)copy.dir_used + 1;
        u8 *d = CALL(fn_VirtualAlloc, VirtualAlloc)(0, size, 0x3000, 4);
        if (!d) {
            if (copy.kind == K_DIR) CALL(fn_CloseHandle, CloseHandle)(copy.handle);
            return -ENOMEM;
        }
        memcpy(d, copy.dir, copy.kind == K_DIR ? size : copy.dir_used);
        copy.dir = d;
    }
    if (st->fds[to].kind != K_FREE) do_close(iat, st, to);
    /* Copies of one file object share its lock. A socket and bytes in memory are used on their own. */
    if (copy.kind == K_SOCKET || copy.kind == K_MEMORY) copy.lock = (u32)to;
    st->fds[to] = copy;
    return to;
}

/* ------------------------------------------------------------------ the two files that std's names need */
static u64 put_text(u8 *out, u64 at, const char *text) { while (*text) out[at++] = (u8)*text++; return at; }

/* Windows' own hosts file, after the names that every PC has. */
static i64 open_hosts(void **iat, struct state *st) {
    u8 *d = CALL(fn_VirtualAlloc, VirtualAlloc)(0, 1 << 20, 0x3000, 4);
    if (!d) return -ENOMEM;
    u64 at = 0;
    i64 real = do_open(iat, st, AT_FDCWD, "C:\\Windows\\System32\\drivers\\etc\\hosts", 0);
    if (real >= 0) {
        i64 n;
        while (at < (1 << 20) - 256 && (n = do_read(iat, &st->fds[real], d + at, (1 << 20) - 256 - at, -1)) > 0) at += (u64)n;
        do_close(iat, st, real);
    }
    at = put_text(d, at, "\n127.0.0.1 localhost\n::1 localhost\n");
    i64 fd = new_fd(st, 0, K_MEMORY, 0);
    if (fd < 0) { CALL(fn_VirtualFree, VirtualFree)(d, 0, 0x8000); return fd; }
    st->fds[fd].dir = d;
    st->fds[fd].dir_used = (u32)at;
    return fd;
}

typedef HANDLE (API *fn_LoadLibraryExW)(const wchar *, HANDLE, u32);

/* Windows looks for a DLL beside the program first, and so in a folder of downloads. One of Windows' own is taken from its
   system folder here, whatever lies beside the program. */
static HANDLE load_library(void **iat, const char *name) {
    fn_LoadLibraryExW load = (fn_LoadLibraryExW)CALL(fn_GetProcAddress, GetProcAddress)(
        CALL(fn_LoadLibraryA, LoadLibraryA)("kernel32.dll"), "LoadLibraryExW");
    wchar wide[1024];
    if (!load || CALL(fn_MultiByteToWideChar, MultiByteToWideChar)(65001, 8, name, -1, wide, 1024) <= 0) return 0;
    int is_name = 1;
    for (u32 i = 0; wide[i]; i++) if (wide[i] == '\\' || wide[i] == '/' || wide[i] == ':') is_name = 0;
    HANDLE h = is_name ? load(wide, 0, 0x800) : 0;      /* LOAD_LIBRARY_SEARCH_SYSTEM32 */
    return h ? h : load(wide, 0, 0);
}

/* The name servers that Windows uses, as /etc/resolv.conf lists them. */
static i64 open_resolv(void **iat, struct state *st) {
    HANDLE help = load_library(iat, "iphlpapi.dll");
    fn_GetNetworkParams get = help ? (fn_GetNetworkParams)CALL(fn_GetProcAddress, GetProcAddress)(help, "GetNetworkParams") : 0;
    if (!get) return -ENOENT;
    u32 room = 65536;
    u8 *info = CALL(fn_VirtualAlloc, VirtualAlloc)(0, 65536 + 8192, 0x3000, 4);
    if (!info) return -ENOMEM;
    if (get(info, &room)) { CALL(fn_VirtualFree, VirtualFree)(info, 0, 0x8000); return -ENOENT; }
    /* FIXED_INFO: host name [132], domain name [132], current server, then the first IP_ADDR_STRING. The text
       goes after it. */
    u8 *d = info + 65536;
    u64 at = 0;
    if (info[132]) { at = put_text(d, at, "search "); at = put_text(d, at, (const char *)info + 132); d[at++] = '\n'; }
    const u8 *server = info + 272;
    for (u32 i = 0; server && i < 32; i++) {
        if (server[8]) { at = put_text(d, at, "nameserver "); at = put_text(d, at, (const char *)server + 8); d[at++] = '\n'; }
        server = *(const u8 *const *)server;
    }
    for (u64 i = 0; i < at; i++) info[i] = d[i];
    i64 fd = new_fd(st, 0, K_MEMORY, 0);
    if (fd < 0) { CALL(fn_VirtualFree, VirtualFree)(info, 0, 0x8000); return fd; }
    st->fds[fd].dir = info;
    st->fds[fd].dir_used = (u32)at;
    return fd;
}


static void close_socket(struct state *st, HANDLE s) { NET(fn_closesocket, closesocket)(s); }

struct args { i64 a[6]; };

#define A0 (a->a[0])
#define A1 (a->a[1])
#define A2 (a->a[2])
#define A3 (a->a[3])
#define A4 (a->a[4])
#define A5 (a->a[5])

/* ------------------------------------------------------------------ Win32 for programs */
/* System calls above 0x7000 are Windows' own: a program loads a DLL, finds a function and calls it
   with up to 16 integer arguments (Microsoft's order). Windows calls back a window procedure, which
   Rattle code can't be; emu.c gives one that queues each message for the program to read, answers
   WM_PAINT by leaving the window to the program, and ends the message loop when a window is destroyed. */

#define WM_DESTROY 0x0002
#define WM_PAINT 0x000F
#define WM_CLOSE 0x0010
#define WM_ERASEBKGND 0x0014

/* dispatch.S's window_procedure_entry puts r11 in the fifth argument. */

/* Doubles the queue, or gives the first one. Under events_lock. Windows sends more than a program reads in time, and a
   message that is dropped is a key or a click that never happened. */
static void more_events(void **iat, struct state *st) {
    u32 room = st->events_room ? st->events_room * 2 : EVENTS;
    if (room > EVENTS_MOST) return;
    struct event *ring = CALL(fn_VirtualAlloc, VirtualAlloc)(0, room * sizeof(struct event), 0x3000, 4);
    if (!ring) return;
    for (u32 i = 0; i < st->events_count; i++) ring[i] = st->events[(st->events_head + i) % st->events_room];
    if (st->events) CALL(fn_VirtualFree, VirtualFree)(st->events, 0, 0x8000);
    st->events = ring;
    st->events_room = room;
    st->events_head = 0;
}

__attribute__((used, ms_abi)) i64 window_procedure(HANDLE window, u32 message, u64 wparam, i64 lparam,
                                                   struct state *st) {
    void **iat = st->iat;
    CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->events_lock);
    if (st->events_count == st->events_room) more_events(iat, st);
    if (st->events_count < st->events_room) {
        struct event *e = &st->events[(st->events_head + st->events_count) % st->events_room];
        e->window = (u64)window;
        e->message = message;
        e->wparam = wparam;
        e->lparam = (u64)lparam;
        st->events_count++;
    }
    CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->events_lock);
    if (message == WM_PAINT) return 0;              /* the program paints when it reads it */
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_CLOSE && st->keeps_open) return 0;
    if (message == WM_DESTROY) { ((fn_PostQuitMessage)st->procedure_quit)(0); return 0; }
    return ((fn_DefWindowProcW)st->procedure_default)(window, message, wparam, lparam);
}

static i64 win32(void **iat, struct state *st, i64 nr, struct args *a) {
    switch (nr) {
    case 0x7000: {                                  /* win32_library(name) */
        HANDLE h = load_library(iat, (const char *)A0);
        return h ? (i64)h : errno_of(CALL(fn_GetLastError, GetLastError)());
    }
    case 0x7001: {                                  /* win32_symbol(library, name) */
        void *f = CALL(fn_GetProcAddress, GetProcAddress)((HANDLE)A0, (const char *)A1);
        return f ? (i64)f : -ENOENT;
    }
    case 0x7002: {                                  /* win32_call(function, arguments, count) */
        u64 v[16];
        u64 n = (u64)A2 > 16 ? 16 : (u64)A2;
        for (u64 i = 0; i < 16; i++) v[i] = i < n ? ((u64 *)A1)[i] : 0;
        /* Microsoft's convention passes a floating-point argument among the first four in xmm0-xmm3: they get the
           same bits, so a function finds each argument where it looks. */
        __asm__ volatile("movq xmm0, %0\n\tmovq xmm1, %1\n\tmovq xmm2, %2\n\tmovq xmm3, %3" : : "r"(v[0]), "r"(v[1]), "r"(v[2]), "r"(v[3]));
        return (i64)((fn_any)A0)(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7],
                                 v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15]);
    }
    case 0x7003: {                                  /* win32_window_procedure() */
        if (!st->procedure) {
            if (!st->user32) st->user32 = CALL(fn_LoadLibraryA, LoadLibraryA)("user32.dll");
            if (!st->user32) return -ENOENT;
            st->procedure_default = CALL(fn_GetProcAddress, GetProcAddress)(st->user32, "DefWindowProcW");
            st->procedure_quit = CALL(fn_GetProcAddress, GetProcAddress)(st->user32, "PostQuitMessage");
            u8 *t = CALL(fn_VirtualAlloc, VirtualAlloc)(0, 4096, 0x3000, 4);
            if (!t) return -ENOMEM;
            u64 state = (u64)st, entry;
            __asm__("lea %0, [rip + window_procedure_entry]" : "=r"(entry));
            t[0] = 0x49; t[1] = 0xbb; wr64(t + 2, state);     /* mov r11, state */
            t[10] = 0x48; t[11] = 0xb8; wr64(t + 12, entry);  /* mov rax, entry */
            t[20] = 0xff; t[21] = 0xe0;                        /* jmp rax */
            u32 old;
            CALL(fn_VirtualProtect, VirtualProtect)(t, 4096, 0x20, &old);
            st->procedure = t;
        }
        return (i64)st->procedure;
    }
    case 0x7004: {                                  /* win32_next_event(event) */
        i64 got = 0;
        CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->events_lock);
        if (st->events_count) {
            struct event *e = &st->events[st->events_head];
            u8 *out = (u8 *)A0;
            wr64(out, e->window); wr64(out + 8, e->message); wr64(out + 16, e->wparam); wr64(out + 24, e->lparam);
            st->events_head = (st->events_head + 1) % st->events_room;
            st->events_count--;
            got = 1;
        }
        CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->events_lock);
        return got;
    }
    case 0x7005:                                    /* win32_keep_open(yes) */
        st->keeps_open = A0 != 0;
        return 0;
    default:
        return -ENOSYS;
    }
}

/* ------------------------------------------------------------------ the entry */

static i64 call_locked(void **iat, struct state *st, i64 nr, struct args *a);
static i64 file_call(void **iat, struct state *st, i64 nr, struct args *a);

/* Called by dispatch.S on the thread's Windows stack: `cell` is the runtime's cell (state, TLS
   index), and the import table follows it. */
__attribute__((used, ms_abi)) i64 emulate(i64 nr, struct args *a, void **iat, u64 *cell) {
    struct state *st = (struct state *)__atomic_load_n(&cell[0], __ATOMIC_ACQUIRE);
    if (!st) {
        st = init(iat, cell);
        if (!st) return -ENOMEM;
    }
    /* Windows' own calls; they may block (a message loop) or call back, so take no lock. */
    if (nr >= 0x7000 && nr < 0x7100) return win32(iat, st, nr, a);
    if (nr == 7) return do_poll(iat, st, (u8 *)A0, (u64)A1, A2);
    if (nr == 271) {                                    /* ppoll: its time is a timespec */
        i64 *t = (i64 *)A2;
        i64 millis = !t ? -1 : t[0] > 2000000 ? 2000000000 : t[0] * 1000 + (t[1] + 999999) / 1000000;
        return do_poll(iat, st, (u8 *)A0, (u64)A1, millis);
    }
    /* What may wait for someone else (a pipe, a socket, the keyboard) doesn't hold the lock: the one that it waits
       for may be another thread of this program. A file's reads and writes hold it, as one at an offset moves the
       file's position and puts it back. */
    int reads = nr == 0 || nr == 19;
    int writes = nr == 1 || nr == 20 || ((nr == 296 || nr == 328) && A3 < 0);
    int sockets = (nr >= 42 && nr <= 55 && nr != 46 && nr != 47 && nr != 53) || nr == 288;
    if (reads || writes || sockets) {
        struct fd copy;
        CALL(fn_SRWLock, AcquireSRWLockShared)(&st->lock);
        struct fd *f = fd_of(st, A0);
        if (f) copy = *f;
        CALL(fn_SRWLock, ReleaseSRWLockShared)(&st->lock);
        if (!f) return -EBADF;
        if (copy.kind == K_SOCKET) {
            if (nr != 0 && nr != 1 && !sockets) return socket_vector(iat, st, &copy, (struct iovec *)A1, A2, writes);
            return socket_call(iat, st, nr, a->a, &copy);
        }
        if (sockets) return -88;                        /* ENOTSOCK */
        if (copy.kind == K_CONSOLE && reads) {
            if (nr == 0) return console_read(iat, st, copy.handle, (u8 *)A1, (u64)A2);
            struct iovec *v = (struct iovec *)A1;
            for (i64 i = 0; i < A2; i++) if (v[i].len) return console_read(iat, st, copy.handle, v[i].base, v[i].len);
            return 0;
        }
        if (copy.kind == K_PIPE) {
            if (nr == 0) return do_read(iat, &copy, (u8 *)A1, (u64)A2, -1);
            if (nr == 1) return do_write(iat, &copy, (const u8 *)A1, (u64)A2, -1);
            return reads ? do_vector(iat, &copy, (struct iovec *)A1, A2, -1, 0)
                         : pipe_vector(iat, &copy, (struct iovec *)A1, A2);
        }
    }
    i64 r = file_call(iat, st, nr, a);
    if (r != NOT_MINE) return r;
    CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->lock);
    r = call_locked(iat, st, nr, a);
    CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->lock);
    return r;
}

/* The descriptor, with its lock held: it stays what it is until `let_go`. */
static struct fd *hold(void **iat, struct state *st, i64 fd, void **held) {
    CALL(fn_SRWLock, AcquireSRWLockShared)(&st->lock);
    struct fd *f = fd_of(st, fd);
    if (f) {
        *held = &st->fd_locks[f->lock];
        CALL(fn_SRWLock, AcquireSRWLockExclusive)(*held);
    }
    CALL(fn_SRWLock, ReleaseSRWLockShared)(&st->lock);
    return f;
}

static void let_go(void **iat, void *held) { CALL(fn_SRWLock, ReleaseSRWLockExclusive)(held); }

/* A buffer for one path, or -1: then the call goes the way of the others, one at a time. */
static i64 scratch_take(void **iat, struct state *st) {
    for (i64 i = 0; i < SCRATCH; i++) {
        if (__atomic_exchange_n(&st->scratch_busy[i], 1, __ATOMIC_ACQUIRE)) continue;
        if (!st->scratch[i]) st->scratch[i] = CALL(fn_VirtualAlloc, VirtualAlloc)(0, PATH_UNITS * 2, 0x3000, 4);
        if (st->scratch[i]) return i;
        __atomic_store_n(&st->scratch_busy[i], 0, __ATOMIC_RELEASE);
        return -1;
    }
    return -1;
}

static void scratch_give(struct state *st, i64 i) { __atomic_store_n(&st->scratch_busy[i], 0, __ATOMIC_RELEASE); }

/* `path` below `dirfd` as a Windows path in `w`. The descriptor is held only while its folder's path is copied. */
static i64 path_at(void **iat, struct state *st, i64 dirfd, const char *path, wchar *w) {
    if ((i32)dirfd == AT_FDCWD) return win_path(iat, path, 0, w);
    void *held;
    if (!hold(iat, st, dirfd, &held)) return -EBADF;
    i64 error, len;
    const wchar *base = dir_base(st, dirfd, &error);
    len = error ? error : win_path(iat, path, base, w);
    let_go(iat, held);
    return len;
}

static i64 open_beside(void **iat, struct state *st, i64 dirfd, const char *path, u64 flags) {
    i64 slot = scratch_take(iat, st);
    if (slot < 0) return NOT_MINE;
    wchar *w = st->scratch[slot];
    HANDLE h;
    int is_dir;
    i64 len = path_at(iat, st, dirfd, path, w), r = len;
    if (len >= 0 && st->pack) {
        CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->lock);
        r = pack_open(iat, st, w, len, flags);
        CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->lock);
        if (r != NOT_MINE) {
            scratch_give(st, slot);
            return r;
        }
        r = len;
    }
    if (len >= 0) r = open_path(iat, w, flags, &h, &is_dir);
    if (r >= 0) {
        CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->lock);
        r = keep_open(iat, st, h, is_dir, flags, w, len);
        CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->lock);
    }
    scratch_give(st, slot);
    return r;
}

/* A file or folder leaves the table under `lock` and is closed after it. Its lock is held over both, so no read of
   another thread is inside its handle when that closes. Everything else closes as before, under `lock`. */
static i64 close_beside(void **iat, struct state *st, i64 fd) {
    fd = (i32)fd;
    CALL(fn_SRWLock, AcquireSRWLockExclusive)(&st->lock);
    struct fd *f = fd_of(st, fd);
    if (!f || (f->kind != K_FILE && f->kind != K_DIR)) {
        i64 r = do_close(iat, st, fd);
        CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->lock);
        return r;
    }
    void *held = &st->fd_locks[f->lock];
    CALL(fn_SRWLock, AcquireSRWLockExclusive)(held);
    HANDLE h = f->handle;
    u8 *dir = f->dir;
    zero(f, sizeof *f);
    CALL(fn_SRWLock, ReleaseSRWLockExclusive)(&st->lock);
    if (fd > 2 && h) CALL(fn_CloseHandle, CloseHandle)(h);
    if (dir) CALL(fn_VirtualFree, VirtualFree)(dir, 0, 0x8000);
    let_go(iat, held);
    return 0;
}

static i64 stat_beside(void **iat, struct state *st, i64 dirfd, const char *path, u64 flags, struct meta *m) {
    if ((flags & AT_EMPTY_PATH) && path && path[0] == 0) {
        void *held;
        struct fd *f = hold(iat, st, dirfd, &held);
        if (!f) return -EBADF;
        i64 r = meta_of(iat, f, m);
        let_go(iat, held);
        return r;
    }
    if (null_meta(path, m)) return 0;
    i64 slot = scratch_take(iat, st);
    if (slot < 0) return NOT_MINE;
    i64 len = path_at(iat, st, dirfd, path, st->scratch[slot]);
    i64 r = len < 0 ? len : meta_path(iat, st, st->scratch[slot], flags, m);
    scratch_give(st, slot);
    return r;
}

/* Opening, closing, reading and asking about files: what a program that loads sources does from all of its threads. */
static i64 file_call(void **iat, struct state *st, i64 nr, struct args *a) {
    struct meta m;
    struct fd *f;
    void *held;
    i64 r;
    switch (nr) {
    case 2: case 257: {                                 /* open, openat */
        const char *path = (const char *)(nr == 2 ? A0 : A1);
        if (path && (same_text(path, "/dev/null") || same_text(path, "/etc/hosts") || same_text(path, "/etc/resolv.conf")))
            return NOT_MINE;
        return open_beside(iat, st, nr == 2 ? AT_FDCWD : A0, path, (u64)(nr == 2 ? A1 : A2));
    }
    case 3:                                             /* close */
        return close_beside(iat, st, A0);
    case 4: case 6:                                     /* stat, lstat */
        if ((r = stat_beside(iat, st, AT_FDCWD, (const char *)A0, nr == 6 ? 0x100 : 0, &m)) < 0) return r;
        fill_stat((u8 *)A1, &m);
        return 0;
    case 262:                                           /* newfstatat */
        if ((r = stat_beside(iat, st, A0, (const char *)A1, (u64)A3, &m)) < 0) return r;
        fill_stat((u8 *)A2, &m);
        return 0;
    case 332:                                           /* statx */
        if ((r = stat_beside(iat, st, A0, (const char *)A1, (u64)A2, &m)) < 0) return r;
        fill_statx((u8 *)A4, &m);
        return 0;
    case 0: case 5: case 8: case 17: case 19: case 217: case 295: case 327:
        break;
    default:
        return NOT_MINE;
    }
    if (!(f = hold(iat, st, A0, &held))) return -EBADF;
    switch (nr) {
    case 0: r = do_read(iat, f, (u8 *)A1, (u64)A2, -1); break;
    case 17: r = A3 < 0 ? -EINVAL : do_read(iat, f, (u8 *)A1, (u64)A2, A3); break;
    case 19: r = do_vector(iat, f, (struct iovec *)A1, A2, -1, 0); break;
    case 295: case 327: r = do_vector(iat, f, (struct iovec *)A1, A2, A3 < 0 ? -1 : A3, 0); break;
    case 217: r = do_getdents(iat, st, f, (u8 *)A1, (u64)A2); break;
    case 5:                                             /* fstat */
        if ((r = meta_of(iat, f, &m)) == 0) fill_stat((u8 *)A1, &m);
        break;
    default:                                            /* lseek */
        if (f->kind == K_NULL || f->device) r = 0;
        else if (f->kind == K_MEMORY && f->datagrams) r = seek_packed(f, A1, A2);
        else if (f->kind != K_FILE) r = -ESPIPE;
        else {
            i64 to = 0;
            r = CALL(fn_SetFilePointerEx, SetFilePointerEx)(f->handle, A1, &to, (u32)A2)
                    ? to : errno_of(CALL(fn_GetLastError, GetLastError)());
        }
    }
    let_go(iat, held);
    return r;
}

typedef u32 (API *fn_GetModuleFileNameW)(HANDLE, wchar *, u32);

/* What /proc/self/exe links to, which std's current_exe reads. As readlink does, it cuts what the buffer has no room for. */
static i64 program_path(void **iat, struct state *st, char *buf, u64 size) {
    fn_GetModuleFileNameW get = (fn_GetModuleFileNameW)of_kernel(iat, "GetModuleFileNameW");
    u32 n = get ? get(0, st->path_a, PATH_UNITS) : 0;
    if (!n || n >= PATH_UNITS) return -ENOENT;
    if ((i32)size <= 0) return -EINVAL;
    char *text = (char *)st->path_b;
    i64 length = linux_path(iat, st->path_a, text, sizeof st->path_b);
    if (length < 0) return length;
    if ((u64)length > size) length = (i64)size;
    for (i64 i = 0; i < length; i++) buf[i] = text[i];
    return length;
}

/* A write that the disk refuses may be told here alone, so a failed flush is said. Windows flushes through a handle that
   may write and Linux through any, so a file that is open for reading gets such a handle. A read-only file refuses one:
   nothing was written to it through this descriptor. */
static i64 flush_file(void **iat, struct fd *f) {
    if (CALL(fn_FlushFileBuffers, FlushFileBuffers)(f->handle)) return 0;
    u32 e = CALL(fn_GetLastError, GetLastError)();
    if (e != 5 || (f->flags & O_ACCMODE)) return errno_of(e);
    fn_ReOpenFile reopen = (fn_ReOpenFile)of_kernel(iat, "ReOpenFile");
    HANDLE writes = reopen ? reopen(f->handle, GENERIC_WRITE, FILE_SHARE_ALL, 0) : INVALID_HANDLE;
    if (writes == INVALID_HANDLE) return 0;
    i64 r = CALL(fn_FlushFileBuffers, FlushFileBuffers)(writes) ? 0 : errno_of(CALL(fn_GetLastError, GetLastError)());
    CALL(fn_CloseHandle, CloseHandle)(writes);
    return r;
}

static i64 change_folder(void **iat, struct state *st, const char *path) {
    i64 len = win_path(iat, path, 0, st->path_a);
    if (len < 0) return len;
    wchar *w = st->path_a;
    /* SetCurrentDirectoryW takes no "\\?\", so it would drop a dot or space at the end of a name and go elsewhere. */
    for (i64 i = 4; i < len; i++)
        if ((w[i] == '.' || w[i] == ' ') && (w[i + 1] == '\\' || !w[i + 1])) return -EINVAL;
    if (w[4] == 'U' && w[5] == 'N' && w[6] == 'C' && w[7] == '\\') { w += 6; w[0] = '\\'; }
    else if (w[5] == ':') w += 4;
    if (!CALL(fn_SetCurrentDirectoryW, SetCurrentDirectoryW)(w)) return path_errno(iat, w, CALL(fn_GetLastError, GetLastError)());
    return 0;
}

static i64 call_locked(void **iat, struct state *st, i64 nr, struct args *a) {
    struct fd *f;
    struct meta m;
    i64 r, error;
    switch (nr) {
    case 0:                                             /* read */
        if (!(f = fd_of(st, A0))) return -EBADF;
        return do_read(iat, f, (u8 *)A1, (u64)A2, -1);
    case 17:                                            /* pread64 */
        if (!(f = fd_of(st, A0))) return -EBADF;
        if (A3 < 0) return -EINVAL;
        return do_read(iat, f, (u8 *)A1, (u64)A2, A3);
    case 19:                                            /* readv */
        if (!(f = fd_of(st, A0))) return -EBADF;
        return do_vector(iat, f, (struct iovec *)A1, A2, -1, 0);
    case 295: case 327:                                 /* preadv, preadv2: at -1, where the file is */
        if (!(f = fd_of(st, A0))) return -EBADF;
        return do_vector(iat, f, (struct iovec *)A1, A2, A3 < 0 ? -1 : A3, 0);
    case 41:                                            /* socket */
        return do_socket(iat, st, A0, A1, A2);
    case 53:                                            /* socketpair: only of Unix sockets, which are not here */
        return -97;
    case 1:                                             /* write */
        if (!(f = fd_of(st, A0))) return -EBADF;
        {
            void *held = &st->fd_locks[f->lock];
            CALL(fn_SRWLock, AcquireSRWLockExclusive)(held);
            r = do_write(iat, f, (const u8 *)A1, (u64)A2, -1);
            CALL(fn_SRWLock, ReleaseSRWLockExclusive)(held);
            return r;
        }
    case 18:                                            /* pwrite64 */
        if (!(f = fd_of(st, A0))) return -EBADF;
        {
            void *held = &st->fd_locks[f->lock];
            CALL(fn_SRWLock, AcquireSRWLockExclusive)(held);
            r = do_write(iat, f, (const u8 *)A1, (u64)A2, A3);
            CALL(fn_SRWLock, ReleaseSRWLockExclusive)(held);
            return r;
        }
    case 20:                                            /* writev */
        if (!(f = fd_of(st, A0))) return -EBADF;
        {
            void *held = &st->fd_locks[f->lock];
            CALL(fn_SRWLock, AcquireSRWLockExclusive)(held);
            r = do_vector(iat, f, (struct iovec *)A1, A2, -1, 1);
            CALL(fn_SRWLock, ReleaseSRWLockExclusive)(held);
            return r;
        }
    case 296: case 328:                                 /* pwritev, pwritev2 */
        if (!(f = fd_of(st, A0))) return -EBADF;
        {
            void *held = &st->fd_locks[f->lock];
            CALL(fn_SRWLock, AcquireSRWLockExclusive)(held);
            r = do_vector(iat, f, (struct iovec *)A1, A2, A3, 1);
            CALL(fn_SRWLock, ReleaseSRWLockExclusive)(held);
            return r;
        }
    case 2:                                             /* open */
        A3 = A2; A2 = A1; A1 = A0; A0 = AT_FDCWD;
        __attribute__((fallthrough));
    case 257:                                           /* openat */
        if (A1 && same_text((const char *)A1, "/dev/null")) return new_fd(st, 0, K_NULL, (u32)A2);
        if (A1 && same_text((const char *)A1, "/etc/hosts")) return open_hosts(iat, st);
        if (A1 && same_text((const char *)A1, "/etc/resolv.conf")) return open_resolv(iat, st);
        return do_open(iat, st, A0, (const char *)A1, (u64)A2);
    case 3:                                             /* close */
        return do_close(iat, st, A0);
    case 8: {                                           /* lseek */
        if (!(f = fd_of(st, A0))) return -EBADF;
        if (f->kind == K_NULL) return 0;
        if (f->device) return 0;
        if (f->kind == K_MEMORY && f->datagrams) return seek_packed(f, A1, A2);
        if (f->kind != K_FILE) return -ESPIPE;
        i64 to = 0;
        if (!CALL(fn_SetFilePointerEx, SetFilePointerEx)(f->handle, A1, &to, (u32)A2))
            return errno_of(CALL(fn_GetLastError, GetLastError)());
        return to;
    }
    case 5:                                             /* fstat */
        if (!(f = fd_of(st, A0))) return -EBADF;
        if ((r = meta_of(iat, f, &m)) < 0) return r;
        fill_stat((u8 *)A1, &m);
        return 0;
    case 4: case 6:                                     /* stat, lstat */
        if ((r = meta_at(iat, st, AT_FDCWD, (const char *)A0, nr == 6 ? 0x100 : 0, &m)) < 0) return r;
        fill_stat((u8 *)A1, &m);
        return 0;
    case 262:                                           /* newfstatat */
        if ((r = meta_at(iat, st, A0, (const char *)A1, (u64)A3, &m)) < 0) return r;
        fill_stat((u8 *)A2, &m);
        return 0;
    case 332:                                           /* statx */
        if ((r = meta_at(iat, st, A0, (const char *)A1, (u64)A2, &m)) < 0) return r;
        fill_statx((u8 *)A4, &m);
        return 0;
    case 217:                                           /* getdents64 */
        if (!(f = fd_of(st, A0))) return -EBADF;
        return do_getdents(iat, st, f, (u8 *)A1, (u64)A2);
    case 79: {                                          /* getcwd */
        u32 n = CALL(fn_GetCurrentDirectoryW, GetCurrentDirectoryW)(PATH_UNITS, st->path_a);
        if (n == 0 || n >= PATH_UNITS) return -ERANGE;
        r = linux_path(iat, st->path_a, (char *)A0, (u64)A1);
        return r < 0 ? r : r + 1;
    }
    case 80:                                            /* chdir */
        return change_folder(iat, st, (const char *)A0);
    case 83: case 258: {                                /* mkdir, mkdirat */
        const wchar *base = nr == 83 ? 0 : dir_base(st, A0, &error);
        if (nr == 258 && error) return error;
        if ((r = win_path(iat, (const char *)(nr == 83 ? A0 : A1), base, st->path_a)) < 0) return r;
        if (!CALL(fn_CreateDirectoryW, CreateDirectoryW)(st->path_a, 0))
            return path_errno(iat, st->path_a, CALL(fn_GetLastError, GetLastError)());
        return 0;
    }
    case 84: case 87: case 263: {                       /* rmdir, unlink, unlinkat */
        const wchar *base = nr == 263 ? dir_base(st, A0, &error) : 0;
        if (nr == 263 && error) return error;
        if ((r = win_path(iat, (const char *)(nr == 263 ? A1 : A0), base, st->path_a)) < 0) return r;
        int dir = nr == 84 || (nr == 263 && (A2 & AT_REMOVEDIR));
        if (!dir && packed_file(iat, st, st->path_a)) return -EROFS;
        i32 ok = dir ? CALL(fn_RemoveDirectoryW, RemoveDirectoryW)(st->path_a)
                     : CALL(fn_DeleteFileW, DeleteFileW)(st->path_a);
        if (!ok) {
            u32 e = CALL(fn_GetLastError, GetLastError)();
            /* A link to a folder goes as a folder does, and what it leads to stays. */
            if (!dir && e == 5 && is_link_at(iat, st->path_a) && CALL(fn_RemoveDirectoryW, RemoveDirectoryW)(st->path_a)) return 0;
            u32 attributes = e == 5 ? CALL(fn_GetFileAttributesW, GetFileAttributesW)(st->path_a) : 0xffffffffu;
            if (attributes == 0xffffffffu) return path_errno(iat, st->path_a, e);
            if (!dir && (attributes & FILE_ATTRIBUTE_DIRECTORY)) return -EISDIR;
            return attributes & 1 /* read-only */ ? delete_read_only(iat, st->path_a) : path_errno(iat, st->path_a, e);
        }
        return 0;
    }
    case 82: case 264: case 316: {                     /* rename, renameat, renameat2 */
        const char *from = (const char *)(nr == 82 ? A0 : A1);
        const char *to = (const char *)(nr == 82 ? A1 : A3);
        const wchar *base_from = nr == 82 ? 0 : dir_base(st, A0, &error);
        if (nr != 82 && error) return error;
        const wchar *base_to = nr == 82 ? 0 : dir_base(st, A2, &error);
        if (nr != 82 && error) return error;
        if ((r = win_path(iat, from, base_from, st->path_a)) < 0) return r;
        if ((r = win_path(iat, to, base_to, st->path_b)) < 0) return r;
        if (packed_file(iat, st, st->path_a) || packed_file(iat, st, st->path_b)) return -EROFS;
        u32 replace = (nr == 316 && (A4 & 1)) ? 0 : 1;   /* RENAME_NOREPLACE */
        if (replace && (r = same_kind(iat, st)) < 0) return r;
        if (!CALL(fn_MoveFileExW, MoveFileExW)(st->path_a, st->path_b, replace | 2)) {
            u32 e = CALL(fn_GetLastError, GetLastError)();
            if (e == 5 && replace) {
                u32 why = rename_over(st, iat);
                if (!why || why == 145) e = why;        /* done, or the folder that is to go isn't empty */
            }
            if (e) return rename_errno(iat, st, e);
        }
        return 0;
    }
    case 76: case 77: {                                 /* truncate, ftruncate */
        HANDLE h;
        i64 opened = -1;
        void *held = 0;                                 /* a file that is opened here is seen by no other thread */
        int appends = 0;
        if (nr == 76) {
            if ((opened = do_open(iat, st, AT_FDCWD, (const char *)A0, O_WRONLY)) < 0) return opened;
            h = st->fds[opened].handle;
        } else {
            if (!(f = fd_of(st, A0))) return -EBADF;
            if (f->kind == K_FILE && !(f->flags & O_ACCMODE)) return -EINVAL;   /* not open for writing */
            h = f->handle;
            appends = (f->flags & O_APPEND) != 0;
            held = &st->fd_locks[f->lock];
        }
        if (held) CALL(fn_SRWLock, AcquireSRWLockExclusive)(held);
        r = set_length(iat, h, A1, appends);
        if (held) CALL(fn_SRWLock, ReleaseSRWLockExclusive)(held);
        if (opened >= 0) do_close(iat, st, opened);
        return r;
    }
    case 74: case 75:                                   /* fsync, fdatasync */
        if (!(f = fd_of(st, A0))) return -EBADF;
        return f->kind == K_FILE ? flush_file(iat, f) : 0;
    case 21: case 269: case 439: {                      /* access, faccessat, faccessat2 */
        const wchar *base = nr == 21 ? 0 : dir_base(st, A0, &error);
        if (nr != 21 && error) return error;
        if (null_meta((const char *)(nr == 21 ? A0 : A1), &m)) return (nr == 21 ? A1 : A2) & 1 ? -EACCES : 0;   /* X_OK */
        if ((r = win_path(iat, (const char *)(nr == 21 ? A0 : A1), base, st->path_a)) < 0) return r;
        if (pack_find(iat, st, st->path_a) >= 0) return (u64)(nr == 21 ? A1 : A2) & 2 ? -EROFS : 0;
        u32 attributes = CALL(fn_GetFileAttributesW, GetFileAttributesW)(st->path_a);
        if (attributes == 0xffffffffu) return path_errno(iat, st->path_a, CALL(fn_GetLastError, GetLastError)());
        u64 mode = (u64)(nr == 21 ? A1 : A2);
        if ((mode & 2) && (attributes & FILE_ATTRIBUTE_READONLY) && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return -EACCES;
        return 0;
    }
    case 89: case 267: {                                /* readlink, readlinkat: no links but one */
        const char *name = (const char *)(nr == 89 ? A0 : A1);
        if (!name || !same_text(name, "/proc/self/exe")) return -EINVAL;
        return program_path(iat, st, (char *)(nr == 89 ? A1 : A2), (u64)(nr == 89 ? A2 : A3));
    }
    case 32: case 33: case 292:                         /* dup, dup2, dup3 */
        if (!fd_of(st, A0)) return -EBADF;
        if (nr == 32) return copy_fd(iat, st, (i32)A0, -1, 0);
        A1 = (i32)A1;
        if (A1 < 0 || A1 >= MAX_FDS) return -EBADF;
        if (A1 == (i32)A0) return nr == 292 ? -EINVAL : A1;
        return copy_fd(iat, st, (i32)A0, A1, 0);
    case 22: case 293: {                                /* pipe, pipe2 */
        HANDLE ends[2];
        if (!CALL(fn_CreatePipe, CreatePipe)(&ends[0], &ends[1], 0, 65536))
            return errno_of(CALL(fn_GetLastError, GetLastError)());
        i64 rd = new_fd(st, ends[0], K_PIPE, 0);
        i64 wr = rd < 0 ? rd : new_fd(st, ends[1], K_PIPE, O_WRONLY);
        if (wr < 0) {
            if (rd >= 0) do_close(iat, st, rd);
            CALL(fn_CloseHandle, CloseHandle)(ends[1]);
            return wr;
        }
        if (nr == 293 && (A1 & O_NONBLOCK)) {
            if ((r = pipe_waits(iat, &st->fds[rd], (u32)A1)) < 0 || (r = pipe_waits(iat, &st->fds[wr], O_WRONLY | (u32)A1)) < 0) {
                do_close(iat, st, rd);
                do_close(iat, st, wr);
                return r;
            }
        }
        ((i32 *)A0)[0] = (i32)rd;
        ((i32 *)A0)[1] = (i32)wr;
        return 0;
    }
    case 72: {                                          /* fcntl */
        if (!(f = fd_of(st, A0))) return -EBADF;
        switch (A1) {
        case 1: case 2: return 0;                       /* F_GETFD, F_SETFD */
        case 4:                                         /* F_SETFL */
            if (f->kind == K_SOCKET) {
                set_blocking(st, f->handle, (A2 & O_NONBLOCK) != 0);
                f->flags = (f->flags & ~(u32)O_NONBLOCK) | (u32)(A2 & O_NONBLOCK);
            }
            /* A file's handle appends or doesn't from the open on: to say yes and overwrite would lose data. */
            if (f->kind == K_FILE && ((u32)A2 ^ f->flags) & O_APPEND) return -EINVAL;
            if (f->kind == K_PIPE) return pipe_waits(iat, f, (u32)A2);
            return 0;
        case 3: return f->flags;                        /* F_GETFL */
        case 0: case 1030:                              /* F_DUPFD, F_DUPFD_CLOEXEC */
            if (A2 < 0 || A2 >= MAX_FDS) return -EINVAL;
            return copy_fd(iat, st, (i32)A0, -1, A2);
        default: return -EINVAL;
        }
    }
    case 16:                                            /* ioctl: a socket's FIONBIO and FIONREAD; TCGETS (is it a terminal?) */
        if (!(f = fd_of(st, A0))) return -EBADF;
        if (f->kind == K_SOCKET && (u32)A1 == 0x5421) {
            u32 on = *(const u32 *)A2 != 0;
            set_blocking(st, f->handle, on);
            f->flags = (f->flags & ~(u32)O_NONBLOCK) | (on ? O_NONBLOCK : 0);
            return 0;
        }
        if (f->kind == K_SOCKET && (u32)A1 == 0x541b)
            return NET(fn_ioctlsocket, ioctlsocket)(f->handle, 0x4004667f, (u32 *)A2) ? net_failed(st) : 0;
        if ((u64)A1 == 0x5401) {
            u32 mode;
            return f->kind == K_CONSOLE && CALL(fn_GetConsoleMode, GetConsoleMode)(f->handle, &mode) ? 0 : -ENOTTY;
        }
        return -ENOTTY;
    case 39: return CALL(fn_GetCurrentProcessId, GetCurrentProcessId)();
    case 186: return CALL(fn_GetCurrentProcessId, GetCurrentThreadId)();
    case 110: return 1;                                 /* getppid */
    case 102: case 104: case 107: case 108: return 1000;    /* uid and gid */
    case 63: {                                          /* uname */
        u8 *u = (u8 *)A0;
        zero(u, 6 * 65);
        const char *fields = "Windows\0\0" "10.0\0" "rattle-windows\0" "x86_64";
        u32 name = 64;
        CALL(fn_GetComputerNameA, GetComputerNameA)((char *)u + 65, &name);
        const char *p = fields;
        for (int i = 0; p[i]; i++) u[i] = (u8)p[i];
        p = fields + 9;
        for (int i = 0; p[i]; i++) u[130 + i] = (u8)p[i];
        p = fields + 14;
        for (int i = 0; p[i]; i++) u[195 + i] = (u8)p[i];
        p = fields + 29;
        for (int i = 0; p[i]; i++) u[260 + i] = (u8)p[i];
        return 0;
    }
    case 204: {                                         /* sched_getaffinity: one bit per processor */
        u32 n = CALL(fn_GetActiveProcessorCount, GetActiveProcessorCount)(0xffff);
        u64 size = (u64)A1;
        u8 *mask = (u8 *)A2;
        if (size < 8) return -EINVAL;
        zero(mask, size);
        for (u32 i = 0; i < n && i / 8 < size; i++) mask[i / 8] |= (u8)(1 << (i % 8));
        return 8;
    }
    case 229: {                                         /* clock_getres: 100 ns */
        if (A1) { wr64((u8 *)A1, 0); wr64((u8 *)A1 + 8, 100); }
        return 0;
    }
    case 90: case 91: case 268: case 452: {             /* chmod, fchmod, fchmodat, fchmodat2: read-only or not */
        if (nr == 91) {
            if (!(f = fd_of(st, A0))) return -EBADF;
            return f->kind == K_FILE ? change_attributes(iat, f->handle, 0, (u32)A1) : 0;
        }
        const wchar *base = nr == 90 ? 0 : dir_base(st, A0, &error);
        if (nr != 90 && error) return error;
        if ((r = win_path(iat, (const char *)(nr == 90 ? A0 : A1), base, st->path_a)) < 0) return r;
        HANDLE h = open_attributes(iat, st->path_a);
        if (h == INVALID_HANDLE) return path_errno(iat, st->path_a, CALL(fn_GetLastError, GetLastError)());
        r = change_attributes(iat, h, 0, (u32)(nr == 90 ? A1 : A2));
        CALL(fn_CloseHandle, CloseHandle)(h);
        return r;
    }
    case 280: {                                         /* utimensat, and futimens with no path */
        if (!A1) {
            if (!(f = fd_of(st, A0))) return -EBADF;
            return f->kind == K_FILE ? change_attributes(iat, f->handle, (const i64 *)A2, 0) : -EINVAL;
        }
        const wchar *base = dir_base(st, A0, &error);
        if (error) return error;
        if ((r = win_path(iat, (const char *)A1, base, st->path_a)) < 0) return r;
        HANDLE h = open_attributes(iat, st->path_a);
        if (h == INVALID_HANDLE) return path_errno(iat, st->path_a, CALL(fn_GetLastError, GetLastError)());
        r = change_attributes(iat, h, (const i64 *)A2, 0);
        CALL(fn_CloseHandle, CloseHandle)(h);
        return r;
    }
    case 92: case 93: case 94: case 260:
        return -EPERM;                                  /* chown: Windows' owners aren't numbers */
    default:
        return -ENOSYS;
    }
}
