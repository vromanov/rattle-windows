// Cases for sockets, pipes, copies of descriptors and window messages: what a program written against Linux, or against the
// windows library's words, relies on. The network is 127.0.0.1 alone, and a window is a message-only one, which is nowhere
// on the screen.

/* sockaddr_in of 127.0.0.1 and a port. */
static void loopback(unsigned char *address, int port) {
    memset(address, 0, 16);
    address[0] = 2;
    address[2] = port >> 8; address[3] = port & 255;
    address[4] = 127; address[7] = 1;
}

/* A socket bound to a port that the system picks, or -1. */
static long long bound(int kind, int *port) {
    unsigned char address[16];
    int size = 16;
    long long s = SYS(41, 2, kind, 0, 0, 0, 0);
    loopback(address, 0);
    if (s < 0 || SYS(49, s, address, 16, 0, 0, 0) != 0 || SYS(51, s, address, &size, 0, 0, 0) != 0) return -1;
    *port = address[2] << 8 | address[3];
    return s;
}

static void wait_at_most(long long socket, int milliseconds) {
    long long time[2] = {milliseconds / 1000, (milliseconds % 1000) * 1000};
    SYS(54, socket, 1, 20, time, 16, 0);                  /* SO_RCVTIMEO */
}

static long long milliseconds_now(void) {
    long long t[2];
    SYS(228, 1, t, 0, 0, 0, 0);
    return t[0] * 1000 + t[1] / 1000000;
}

/* A connected pair over 127.0.0.1. */
static int connected(long long *client, long long *served) {
    unsigned char address[16];
    int port = 0, size = 16;
    long long listener = bound(1, &port);
    if (listener < 0 || SYS(50, listener, 1, 0, 0, 0, 0) != 0) return 0;
    *client = SYS(41, 2, 1, 0, 0, 0, 0);
    loopback(address, port);
    if (SYS(42, *client, address, 16, 0, 0, 0) != 0) return 0;
    *served = SYS(43, listener, address, &size, 0, 0, 0);
    SYS(3, listener, 0, 0, 0, 0, 0);
    return *served >= 0;
}

static void socket_cases(void) {
    unsigned char address[16];
    char got[64];
    int port = 0;
    /* A port that nobody listens at: taken, and given back. */
    long long gone = bound(2, &port);
    SYS(3, gone, 0, 0, 0, 0, 0);
    int other = 0;
    long long s = bound(2, &other);
    loopback(address, port);
    long long joined = SYS(42, s, address, 16, 0, 0, 0), sent = SYS(44, s, "x", 1, 0, 0, 0);
    wait_at_most(s, 1000);
    long long r = SYS(45, s, got, sizeof got, 0, 0, 0);
    CHECK(joined == 0 && sent == 1 && r == -111, "sockets: a connected datagram socket hears that no one listens (%lld)", r);
    SYS(3, s, 0, 0, 0, 0, 0);
    s = bound(2, &other);
    loopback(address, port);
    sent = SYS(44, s, "x", 1, 0, address, 16);
    wait_at_most(s, 100);
    r = SYS(45, s, got, sizeof got, 0, 0, 0);
    CHECK(sent == 1 && r == -11, "sockets: and one that isn't connected hears nothing (%lld)", r);
    SYS(3, s, 0, 0, 0, 0, 0);

    /* std's connect_timeout: a connect that doesn't wait, then poll, then the socket's error. */
    s = SYS(41, 2, 1 | 0x800, 0, 0, 0, 0);
    loopback(address, port);
    r = SYS(42, s, address, 16, 0, 0, 0);
    struct { int fd; short want, got; } wanted = {(int)s, 4, 0};
    long long ready = SYS(7, &wanted, 1, 5000, 0, 0, 0);
    int error = 0, size = 4;
    SYS(55, s, 1, 4, &error, &size, 0);
    CHECK(r == -115 && ready == 1 && error == 111, "sockets: a connect that doesn't wait is refused through poll (%lld, %lld, %d)", r, ready, error);
    SYS(3, s, 0, 0, 0, 0, 0);

    long long client = -1, served = -1;
    if (!connected(&client, &served)) { CHECK(0, "sockets: a pair over 127.0.0.1"); return; }
    wait_at_most(served, 100);
    long long from = milliseconds_now();
    r = SYS(45, served, got, sizeof got, 0, 0, 0);
    long long took = milliseconds_now() - from;
    CHECK(r == -11 && took >= 90 && took < 450, "sockets: a read that waits 100 ms gives EAGAIN in time (%lld, %lld ms)", r, took);
    long long more = SYS(44, client, "later", 5, 0, 0, 0);
    r = SYS(45, served, got, sizeof got, 0, 0, 0);
    CHECK(more == 5 && r == 5 && !memcmp(got, "later", 5), "sockets: and the stream goes on after it (%lld)", r);
    SYS(3, served, 0, 0, 0, 0, 0);
    r = 0;
    for (int i = 0; i < 200 && r >= 0; i++) { r = SYS(44, client, "x", 1, 0x4000, 0, 0); Sleep(2); }
    CHECK(r == -32, "sockets: writing to a peer that has closed gives EPIPE (%lld)", r);
    SYS(3, client, 0, 0, 0, 0, 0);

    if (connected(&client, &served)) {
        long long at = SYS(33, client, 90, 0, 0, 0, 0);
        CHECK(at == 90 && SYS(44, 90, "d", 1, 0, 0, 0) == 1 && SYS(45, served, got, 1, 0, 0, 0) == 1, "sockets: dup2 copies one (%lld)", at);
        SYS(3, 90, 0, 0, 0, 0, 0); SYS(3, client, 0, 0, 0, 0, 0); SYS(3, served, 0, 0, 0, 0, 0);
    }
}

struct polled { int fd; short want, got; };

static void pipe_cases(void) {
    int ends[2] = {-1, -1};
    char got[8];
    SYS(22, ends, 0, 0, 0, 0, 0);
    struct polled p = {ends[0], 1, 0};
    long long from = milliseconds_now(), n = SYS(7, &p, 1, 60, 0, 0, 0), took = milliseconds_now() - from;
    CHECK(n == 0 && p.got == 0 && took >= 50, "pipes: poll finds nothing in an empty one, and waits (%lld, %d, %lld ms)", n, p.got, took);
    SYS(1, ends[1], "ab", 2, 0, 0, 0);
    n = SYS(7, &p, 1, 1000, 0, 0, 0);
    CHECK(n == 1 && (p.got & 1), "pipes: and finds what was written (%lld, %d)", n, p.got);
    struct polled w = {ends[1], 4, 0};
    CHECK(SYS(7, &w, 1, 0, 0, 0, 0) == 1 && (w.got & 4), "pipes: the other end takes more (%d)", w.got);
    SYS(0, ends[0], got, 2, 0, 0, 0);
    SYS(3, ends[1], 0, 0, 0, 0, 0);
    p.got = 0;
    n = SYS(7, &p, 1, 1000, 0, 0, 0);
    CHECK(n == 1 && (p.got & 0x10) && SYS(0, ends[0], got, 2, 0, 0, 0) == 0, "pipes: a closed writer is a hang-up and the end (%lld, %d)", n, p.got);
    SYS(3, ends[0], 0, 0, 0, 0, 0);

    SYS(22, ends, 0, 0, 0, 0, 0);
    long long flags = SYS(72, ends[0], 3, 0, 0, 0, 0), set = SYS(72, ends[0], 4, flags | 0x800, 0, 0, 0);
    CHECK(set == 0 && (SYS(72, ends[0], 3, 0, 0, 0, 0) & 0x800), "pipes: F_SETFL takes O_NONBLOCK (%lld)", set);
    SYS(1, ends[1], "z", 1, 0, 0, 0);
    long long r = SYS(0, ends[0], got, 8, 0, 0, 0);
    long long empty = SYS(72, ends[0], 3, 0, 0, 0, 0) & 0x800 ? SYS(0, ends[0], got, 8, 0, 0, 0) : -1000;
    CHECK(r == 1 && empty == -11, "pipes: then an empty one gives EAGAIN (%lld, %lld)", r, empty);
    SYS(3, ends[0], 0, 0, 0, 0, 0); SYS(3, ends[1], 0, 0, 0, 0, 0);

    SYS(293, ends, 0x800, 0, 0, 0, 0);
    static char block[4096];
    empty = SYS(72, ends[0], 3, 0, 0, 0, 0) & 0x800 ? SYS(0, ends[0], got, 8, 0, 0, 0) : -1000;
    long long total = 0, last = 0;
    if (SYS(72, ends[1], 3, 0, 0, 0, 0) & 0x800)
        while (total < 1 << 22 && (last = SYS(1, ends[1], block, sizeof block, 0, 0, 0)) > 0) total += last;
    CHECK(empty == -11 && last == -11 && total > 0, "pipes: pipe2 with O_NONBLOCK, reading an empty one and filling it (%lld, %lld after %lld)", empty, last, total);
    SYS(3, ends[0], 0, 0, 0, 0, 0); SYS(3, ends[1], 0, 0, 0, 0, 0);
}

static void descriptor_cases(void) {
    enter_case("f-dup");
    SYS(83, "d", 0755, 0, 0, 0, 0);
    put_text("d/x", "ex");
    long long dir = open_at(-100, "d", 0x10000), copy = SYS(32, dir, 0, 0, 0, 0, 0);
    long long below = open_at(copy, "x", 0);
    char got[8] = {0};
    CHECK(copy >= 3 && below >= 0 && SYS(0, below, got, 2, 0, 0, 0) == 2 && !strcmp(got, "ex"), "dup: the copy of a folder's descriptor is a folder (%lld)", below);
    SYS(3, dir, 0, 0, 0, 0, 0);
    static char entries[1024];
    CHECK(SYS(217, copy, entries, sizeof entries, 0, 0, 0) > 0, "dup: and is listed after the first is closed");
    SYS(3, copy, 0, 0, 0, 0, 0); SYS(3, below, 0, 0, 0, 0, 0);

    long long f = open_at(-100, "d/x", 0), high = SYS(72, f, 1030, 100, 0, 0, 0), low = SYS(72, f, 0, 0, 0, 0, 0);
    CHECK(high >= 100 && low >= 0 && low < 100, "dup: F_DUPFD starts at the number that it is given (%lld, %lld)", high, low);
    SYS(3, high, 0, 0, 0, 0, 0); SYS(3, low, 0, 0, 0, 0, 0); SYS(3, f, 0, 0, 0, 0, 0);

    long long hosts = open_at(-100, "/etc/hosts", 0), twin = SYS(32, hosts, 0, 0, 0, 0, 0);
    char a[12] = {0}, b[12] = {0};
    SYS(0, hosts, a, 4, 0, 0, 0);
    long long n = SYS(0, twin, b, 4, 0, 0, 0);
    CHECK(twin >= 3 && n == 4 && SYS(3, hosts, 0, 0, 0, 0, 0) == 0 && SYS(0, twin, b, 4, 0, 0, 0) == 4, "dup: a file that the layer holds in memory is copied too (%lld)", twin);
    SYS(3, twin, 0, 0, 0, 0, 0);

    put_text("appended", "ab");
    f = open_at(-100, "appended", 1);
    long long now = SYS(72, f, 3, 0, 0, 0, 0), set = SYS(72, f, 4, now | 0x400, 0, 0, 0);
    if (set == 0) SYS(1, f, "c", 1, 0, 0, 0);
    CHECK(set == -22 || !strcmp(text_of("appended"), "abc"), "dup: F_SETFL takes O_APPEND or says no (%lld, %s)", set, text_of("appended"));
    CHECK(SYS(72, f, 4, now | 0x800, 0, 0, 0) == 0, "dup: and takes O_NONBLOCK of a file, which changes nothing");
    SYS(3, f, 0, 0, 0, 0, 0);

    SYS(83, "one", 0755, 0, 0, 0, 0); SYS(83, "two", 0755, 0, 0, 0, 0);
    put_text("one/in", "1");
    long long r = SYS(82, "one", "two", 0, 0, 0, 0);
    CHECK(r == 0 && !strcmp(text_of("two/in"), "1") && !on_disk(L"one"), "dup: a folder is renamed over an empty folder (%lld)", r);
    SYS(83, "one", 0755, 0, 0, 0, 0);
    r = SYS(82, "one", "two", 0, 0, 0, 0);
    CHECK(r == -39 && !strcmp(text_of("two/in"), "1") && on_disk(L"one"), "dup: and not over a full one (%lld)", r);
    r = SYS(82, "two", "two", 0, 0, 0, 0);
    CHECK(r == 0 && !strcmp(text_of("two/in"), "1"), "dup: a folder renamed to itself stays (%lld)", r);

    char st[144];
    r = SYS(4, "/dev/null", st, 0, 0, 0, 0);
    CHECK(r == 0 && (*(unsigned *)(st + 24) & 0170000) == 0020000 && SYS(21, "/dev/null", 6, 0, 0, 0, 0) == 0, "dup: /dev/null is there for stat too (%lld)", r);
    leave_case("f-dup");
}

/* The messages of a window wait for the program, however many. */
static void window_cases(void) {
    long long user32 = SYS(0x7000, "user32.dll", 0, 0, 0, 0, 0), kernel32 = SYS(0x7000, "kernel32.dll", 0, 0, 0, 0, 0);
    long long procedure = SYS(0x7003, 0, 0, 0, 0, 0, 0);
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = (WNDPROC)procedure; wc.hInstance = GetModuleHandleW(0); wc.lpszClassName = L"RattleQueue";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(0, L"RattleQueue", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, wc.hInstance, 0);
    unsigned char event[32];
    while (SYS(0x7004, event, 0, 0, 0, 0, 0) == 1) {}
    for (int i = 0; i < 5000; i++) SendMessageW(window, WM_APP, i, 0);
    int got = 0, ordered = 1;
    while (SYS(0x7004, event, 0, 0, 0, 0, 0) == 1) {
        if (*(uint64_t *)(event + 8) != WM_APP) continue;
        if (*(uint64_t *)(event + 16) != (uint64_t)got) ordered = 0;
        got++;
    }
    CHECK(window && got == 5000 && ordered, "windows: 5,000 messages that no one has read yet all arrive, in order (%d)", got);

    /* As windows::last_error asks: the library is loaded and the function found first. */
    unsigned long long args[16] = {0};
    args[0] = (unsigned long long)L"no-such-file-here";
    long long remove = SYS(0x7001, kernel32, "DeleteFileW", 0, 0, 0, 0);
    long long removed = SYS(0x7002, remove, args, 1, 0, 0, 0);
    long long again = SYS(0x7000, "kernel32.dll", 0, 0, 0, 0, 0);
    long long ask = SYS(0x7001, again, "GetLastError", 0, 0, 0, 0);
    long long error = SYS(0x7002, ask, args, 0, 0, 0, 0);
    CHECK((int)removed == 0 && (int)error == 2, "windows: the last error is still the failed call's after the next one is looked up (%lld)", error);
    DestroyWindow(window);
    while (SYS(0x7004, event, 0, 0, 0, 0, 0) == 1) {}
    MSG message;
    while (PeekMessageW(&message, 0, 0, 0, PM_REMOVE)) {}
    (void)user32;
}

static void rest_cases(void) {
    socket_cases();
    pipe_cases();
    descriptor_cases();
    window_cases();
}
