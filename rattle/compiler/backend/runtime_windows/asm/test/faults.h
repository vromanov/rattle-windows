// Cases for what a program written against Linux relies on and the layer once did otherwise. Each works in a folder of its
// own and leaves nothing behind: names that only "\\?\" can remove are removed through it.

/* The full name of `name` in the current folder, as Windows takes it exactly. */
static const wchar_t *exact(const wchar_t *name) {
    static wchar_t full[4][1200]; static int turn;
    wchar_t *out = full[turn++ & 3];
    wcscpy(out, L"\\\\?\\");
    GetCurrentDirectoryW(1000, out + 4);
    wcscat(out, L"\\");
    wcscat(out, name);
    return out;
}

static int on_disk(const wchar_t *name) { return GetFileAttributesW(exact(name)) != INVALID_FILE_ATTRIBUTES; }

/* Removes the folder and all in it, by exact names. */
static void wipe_exact(const wchar_t *folder) {
    WIN32_FIND_DATAW found;
    size_t length = wcslen(folder);
    wchar_t *pattern = malloc((length + 4) * sizeof *pattern);
    swprintf(pattern, length + 4, L"%ls\\*", folder);
    HANDLE h = FindFirstFileW(pattern, &found);
    free(pattern);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")) continue;
            size_t room = length + wcslen(found.cFileName) + 2;
            wchar_t *inner = malloc(room * sizeof *inner);
            swprintf(inner, room, L"%ls\\%ls", folder, found.cFileName);
            SetFileAttributesW(inner, FILE_ATTRIBUTE_NORMAL);
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) wipe_exact(inner);
            else DeleteFileW(inner);
            free(inner);
        } while (FindNextFileW(h, &found));
        FindClose(h);
    }
    RemoveDirectoryW(folder);
}

static long long open_at(long long dir, const char *name, int flags) { return SYS(257, dir, name, flags, 0644, 0, 0); }

/* Makes the file with this text: the answer of open, or of write if that failed. */
static long long put_text(const char *name, const char *text) {
    long long fd = open_at(-100, name, 0x241);
    if (fd < 0) return fd;
    long long n = SYS(1, fd, text, strlen(text), 0, 0, 0);
    SYS(3, fd, 0, 0, 0, 0, 0);
    return n;
}

/* The file's text, or "<errno>". */
static const char *text_of(const char *name) {
    static char text[4][128]; static int turn;
    char *out = text[turn++ & 3];
    long long fd = open_at(-100, name, 0);
    if (fd < 0) { snprintf(out, 128, "<%lld>", -fd); return out; }
    long long n = SYS(0, fd, out, 100, 0, 0, 0);
    SYS(3, fd, 0, 0, 0, 0, 0);
    if (n < 0) snprintf(out, 128, "<%lld>", -n);
    else out[n] = 0;
    return out;
}

/* Goes into a new folder of the case's own, and out of it again with nothing left. */
static void enter_case(const char *name) {
    wchar_t wide[64];
    MultiByteToWideChar(65001, 0, name, -1, wide, 64);
    wipe_exact(exact(wide));
    SYS(83, name, 0755, 0, 0, 0, 0);
    SYS(80, name, 0, 0, 0, 0, 0);
}

static void leave_case(const char *name) {
    wchar_t wide[64];
    MultiByteToWideChar(65001, 0, name, -1, wide, 64);
    SYS(80, "..", 0, 0, 0, 0, 0);
    wipe_exact(exact(wide));
}

/* A name means the file that has exactly that name, however long the path is. */
static void names_cases(void) {
    enter_case("f-names");
    put_text("one", "first");
    long long dot = put_text("one.", "second"), space = put_text("one ", "third");
    CHECK(dot == 6 && space == 5 && !strcmp(text_of("one"), "first") && !strcmp(text_of("one."), "second") && !strcmp(text_of("one "), "third"),
          "names: \"one\", \"one.\" and \"one \" are three files (%s, %s, %s)", text_of("one"), text_of("one."), text_of("one "));
    put_text("keep", "data");
    long long r = SYS(87, "keep.", 0, 0, 0, 0, 0);
    CHECK(r == -2 && !strcmp(text_of("keep"), "data"), "names: removing \"keep.\", which there is none of, leaves \"keep\" (%lld, %s)", r, text_of("keep"));
    CHECK(put_text("...", "dots") == 4 && on_disk(L"...") && !strcmp(text_of("..."), "dots"), "names: \"...\" is a file like any");

    char part[101], deep[400];
    memset(part, 'q', 100); part[100] = 0;
    SYS(83, part, 0755, 0, 0, 0, 0);
    snprintf(deep, sizeof deep, "%s/%s", part, part);
    long long made = SYS(83, deep, 0755, 0, 0, 0, 0);
    snprintf(deep, sizeof deep, "%s/%s/%s", part, part, part);
    long long wrote = put_text(deep, "far");
    char st[144];
    CHECK(made == 0 && wrote == 3 && !strcmp(text_of(deep), "far") && SYS(4, deep, st, 0, 0, 0, 0) == 0 && *(long long *)(st + 48) == 3,
          "names: a path of 302 bytes is made, written, read and asked about (%lld, %lld)", made, wrote);
    char moved[400];
    snprintf(moved, sizeof moved, "%s/%s/moved", part, part);
    CHECK(SYS(82, deep, moved, 0, 0, 0, 0) == 0 && SYS(87, moved, 0, 0, 0, 0, 0) == 0, "names: and renamed and removed");
    snprintf(deep, sizeof deep, "%s/%s", part, part);
    long long there = SYS(80, deep, 0, 0, 0, 0, 0);
    CHECK(there < 0 || put_text("near", "x") == 1, "names: chdir to a long path succeeds in that folder or is refused (%lld)", there);
    if (there == 0) { SYS(87, "near", 0, 0, 0, 0, 0); SYS(80, "../..", 0, 0, 0, 0, 0); }

    SYS(83, "d", 0755, 0, 0, 0, 0); SYS(83, "d/sub", 0755, 0, 0, 0, 0);
    put_text("d/x", "ex");
    char cwd[900], full[1000];
    SYS(79, cwd, sizeof cwd, 0, 0, 0, 0);
    snprintf(full, sizeof full, "%s/d/x", cwd);
    CHECK(!strcmp(text_of("d/./x"), "ex") && !strcmp(text_of("d//sub/../x"), "ex") && !strcmp(text_of("d/sub/../../d/x"), "ex") && !strcmp(text_of(full), "ex"),
          "names: \".\", \"..\", a double slash and \"/c/...\" lead to the file");
    snprintf(full, sizeof full, "%c:d/x", cwd[1]);
    char absolute[1000];
    snprintf(absolute, sizeof absolute, "%c:%s/d/x", cwd[1], cwd + 2);
    CHECK(!strcmp(text_of(full), "ex") && !strcmp(text_of(absolute), "ex"), "names: a drive's own current folder, and its root (%s, %s)", text_of(full), text_of(absolute));
    long long dir = open_at(-100, "d", 0x10000);
    long long up = open_at(dir, "sub/../x", 0);
    CHECK(up >= 0 && !strcmp(text_of("d/x"), "ex"), "names: \"..\" below a folder's descriptor (%lld)", up);
    SYS(3, up, 0, 0, 0, 0, 0); SYS(3, dir, 0, 0, 0, 0, 0);
    r = SYS(80, "d", 0, 0, 0, 0, 0);
    CHECK(r == 0 && !strcmp(text_of("x"), "ex") && SYS(80, "..", 0, 0, 0, 0, 0) == 0, "names: chdir and back");
    SYS(83, "dot.", 0755, 0, 0, 0, 0);
    SYS(83, "dot", 0755, 0, 0, 0, 0);
    r = SYS(80, "dot.", 0, 0, 0, 0, 0);
    CHECK(r == -22, "names: chdir into \"dot.\" is refused and not taken for \"dot\" (%lld)", r);
    if (r == 0) SYS(80, "..", 0, 0, 0, 0, 0);

    long long nul = open_at(-100, "nul", 0x241), in = open_at(-100, "d/nul", 0x241), con = open_at(-100, "con", 0x241);
    long long com = open_at(-100, "COM1", 0x241);
    CHECK(nul == -13 && con == -13 && com == -13 && !on_disk(L"nul") && !on_disk(L"con"), "names: a device's name alone is refused (%lld, %lld, %lld)", nul, con, com);
    CHECK(in == -13 || (in >= 0 && put_text("d/nul", "x") == 1), "names: and in a folder it is what Windows makes of it (%lld)", in);
    if (in >= 0) SYS(3, in, 0, 0, 0, 0, 0);
    CHECK(put_text("nul.txt", "x") == 1 || open_at(-100, "nul.txt", 0x241) == -13, "names: \"nul.txt\" is a file or refused, as Windows has it");
    /* Only a name that starts as a device's is asked about, so each start is tried, in either case. */
    long long prn = open_at(-100, "Prn", 0x241), aux = open_at(-100, "aUx", 0x241), lpt = open_at(-100, "LPT1", 0x241);
    CHECK(prn == -13 && aux == -13 && lpt == -13, "names: every kind of device's name is refused (%lld, %lld, %lld)", prn, aux, lpt);
    CHECK(put_text("config", "x") == 1 && put_text("nulls", "x") == 1 && put_text("com", "x") == 1,
          "names: a name that only starts as a device's is a file");

    /* The same folder through the share of its drive. */
    char share[1000];
    wchar_t wide[1000];
    snprintf(share, sizeof share, "\\\\localhost\\%c$%s/d", cwd[1], cwd + 2);
    MultiByteToWideChar(65001, 0, share, -1, wide, 1000);
    for (wchar_t *p = wide; *p; p++) if (*p == L'/') *p = L'\\';
    if (GetFileAttributesW(wide) == INVALID_FILE_ATTRIBUTES) printf("skip names: this drive has no share that opens\n");
    else {
        char below[1100], here[1000];
        snprintf(below, sizeof below, "%s/x", share);
        long long went = SYS(80, share, 0, 0, 0, 0, 0);
        SYS(79, here, sizeof here, 0, 0, 0, 0);
        const char *relative = text_of("sub/../x");
        CHECK(!strcmp(text_of(below), "ex") && (went < 0 || (!strcmp(relative, "ex") && !strncmp(here, "\\\\localhost\\", 12))),
              "names: a share spelled with backslashes, as a path and as the current folder (%lld, %s, %s)", went, relative, here);
        snprintf(below, sizeof below, "%s/x", here);
        CHECK(went < 0 || !strcmp(text_of(below), "ex"), "names: what getcwd says on a share leads back to it");
        SYS(80, cwd, 0, 0, 0, 0, 0);
    }
    leave_case("f-names");
}

/* This program again with these words, in this folder: a case that needs a process of its own. Its lines come out among
   ours, and `input` is its standard input. */
static const wchar_t *extra_word = L"";  /* a last argument that isn't ASCII */

static HANDLE start_again(const char *words, HANDLE input, HANDLE errors, wchar_t *block) {
    wchar_t program[MAX_PATH], line[MAX_PATH + 200];
    GetModuleFileNameW(0, program, MAX_PATH);
    swprintf(line, MAX_PATH + 200, L"\"%ls\" %hs %ls", program, words, extra_word);
    STARTUPINFOW start = {sizeof start};
    PROCESS_INFORMATION made;
    HANDLE self = GetCurrentProcess();
    start.dwFlags = STARTF_USESTDHANDLES;
    DuplicateHandle(self, GetStdHandle(STD_OUTPUT_HANDLE), self, &start.hStdOutput, 0, TRUE, DUPLICATE_SAME_ACCESS);
    start.hStdError = errors ? errors : start.hStdOutput;
    start.hStdInput = input;
    if (input) SetHandleInformation(input, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    if (errors) SetHandleInformation(errors, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    int ok = CreateProcessW(program, line, 0, 0, TRUE, CREATE_UNICODE_ENVIRONMENT, block, 0, &start, &made);
    CloseHandle(start.hStdOutput);
    if (!ok) { printf("FAIL cannot start %s\n", words); failures++; return 0; }
    CloseHandle(made.hThread);
    return made.hProcess;
}

static long long end_of(HANDLE process) {
    DWORD code = 99;
    if (!process) return -1;
    if (WaitForSingleObject(process, 60000) != WAIT_OBJECT_0) TerminateProcess(process, 98);
    WaitForSingleObject(process, INFINITE);
    GetExitCodeProcess(process, &code);
    CloseHandle(process);
    return code;
}

/* Where `name` lies in the table of imports that the layer is given, so that a case can put a function there that fails. */
static int iat_slot(const char *name) {
    int slot = 0, dll = 0;
    for (int i = 0; i < IMPORT_COUNT; i++, slot++) {
        if (IMPORTS[i].dll != dll) { slot++; dll = IMPORTS[i].dll; }
        if (!strcmp(IMPORTS[i].name, name)) return slot;
    }
    printf("FAIL no import %s\n", name); failures++;
    return 0;
}

static LPVOID WINAPI no_room(LPVOID at, SIZE_T size, DWORD type, DWORD protect) {
    if (size >= 32 << 20) return 0;
    return VirtualAlloc(at, size, type, protect);
}

/* What a process that start_again began does. */
static int child_case(const char *name, const char *word) {
    if (!strcmp(name, "nul")) {
        char got[16], st[144], termios[64];
        long long n = SYS(0, 0, got, sizeof got, 0, 0, 0), tty = SYS(16, 0, 0x5401, termios, 0, 0, 0);
        CHECK(n == 0, "nul: reading NUL as standard input gives the end (%lld)", n);
        CHECK(SYS(5, 0, st, 0, 0, 0, 0) == 0 && (*(unsigned *)(st + 24) & 0170000) == 0020000 && tty == -25 && SYS(8, 0, 0, 0, 0, 0, 0) == 0,
              "nul: it is a character device, no terminal, and seeks (%lld)", tty);
        long long copy = SYS(32, 0, 0, 0, 0, 0, 0);
        CHECK(copy >= 3 && SYS(0, copy, got, sizeof got, 0, 0, 0) == 0 && SYS(8, copy, 0, 0, 0, 0, 0) == 0, "nul: and so is its copy (%lld)", copy);
        return failures != 0;
    }
    if (!strcmp(name, "start")) {
        if (!strcmp(word, "no-memory")) iat[iat_slot("VirtualAlloc")] = (uint64_t)no_room;
        else if (!strcmp(word, "halves")) halves_wanted = 1;
        else if (!strncmp(word, "stack=", 6)) stack_wanted = strtoull(word + 6, 0, 10);
        else big_wanted = atoi(word);
        enter_prestart();
        return 2;
    }
    if (!strcmp(name, "append")) {
        char line[32], st[144];
        long long fd = open_at(-100, "log", 0x441);
        while (SYS(4, "go", st, 0, 0, 0, 0) != 0) Sleep(1);
        for (int i = 0; i < 5000; i++) {
            int n = snprintf(line, sizeof line, "%s %08d\n", word, i);
            if (SYS(1, fd, line, n, 0, 0, 0) != n) return 2;
        }
        return fd < 0;
    }
    return 3;
}

static void append_cases(void) {
    enter_case("f-append");
    HANDLE one = start_again("child append AAAA", 0, 0, 0), two = start_again("child append BBBB", 0, 0, 0);
    put_text("go", "");
    long long first = end_of(one), second = end_of(two);
    long long fd = open_at(-100, "log", 0), lines = 0, n;
    static char read[65536];
    while ((n = SYS(0, fd, read, sizeof read, 0, 0, 0)) > 0) for (long long i = 0; i < n; i++) lines += read[i] == '\n';
    SYS(3, fd, 0, 0, 0, 0, 0);
    CHECK(first == 0 && second == 0 && lines == 10000, "append: two processes add 5,000 lines each, and all stay (%lld of 10000)", lines);

    put_text("a", "start");
    fd = open_at(-100, "a", 0x401);
    SYS(8, fd, 0, 0, 0, 0, 0);
    long long wrote = SYS(1, fd, "+w", 2, 0, 0, 0), at = SYS(18, fd, "+p", 2, 0, 0, 0);
    CHECK(wrote == 2 && at == 2 && !strcmp(text_of("a"), "start+w+p"), "append: after lseek, and at a position, it still adds at the end (%s)", text_of("a"));
    char st[144];
    CHECK(SYS(5, fd, st, 0, 0, 0, 0) == 0 && *(long long *)(st + 48) == 9 && SYS(77, fd, 3, 0, 0, 0, 0) == 0 && !strcmp(text_of("a"), "sta"),
          "append: fstat and ftruncate on such a file (%s)", text_of("a"));
    SYS(1, fd, "!", 1, 0, 0, 0);
    SYS(3, fd, 0, 0, 0, 0, 0);
    fd = open_at(-100, "a", 0x402);
    char got[16] = {0};
    CHECK(SYS(0, fd, got, 15, 0, 0, 0) == 4 && !strcmp(got, "sta!"), "append: opened for reading too (%s)", got);
    SYS(3, fd, 0, 0, 0, 0, 0);
    fd = open_at(-100, "a", 0x641);
    CHECK(fd >= 0 && SYS(1, fd, "new", 3, 0, 0, 0) == 3 && !strcmp(text_of("a"), "new"), "append: with O_TRUNC the old text goes (%s)", text_of("a"));
    SYS(3, fd, 0, 0, 0, 0, 0);
    fd = open_at(-100, "a", 0);
    CHECK(SYS(77, fd, 1, 0, 0, 0, 0) == -22 && !strcmp(text_of("a"), "new"), "append: a file that is open for reading alone isn't cut");
    SYS(3, fd, 0, 0, 0, 0, 0);
    leave_case("f-append");
}

/* The environment and the arguments arrive whole, or the program says why it can't start. */
static void start_cases(void) {
    wchar_t *mine = GetEnvironmentStringsW();
    size_t length = 0;
    while (mine[length]) length += wcslen(mine + length) + 1;
    wchar_t *block = malloc((length + 40 * 30010 + 1) * sizeof *block);
    memcpy(block, mine, length * sizeof *block);
    FreeEnvironmentStringsW(mine);
    wchar_t *at = block + length;
    for (int i = 0; i < 40; i++) {
        at += swprintf(at, 8, L"BIG%02d=", i);
        for (int k = 0; k < 30000; k++) *at++ = i % 2 ? 0x4e00 : L'v';   /* three bytes of UTF-8, or one */
        *at++ = 0;
    }
    *at = 0;
    long long code = end_of(start_again("child start 40", 0, 0, block));
    CHECK(code == 0, "start: 2.4 MiB of environment (%lld)", code);
    free(block);

    SetEnvironmentVariableW(L"HALF", L"a\xd800z\x103\x20ac");
    extra_word = L"x\xd800y\xd834\xdd1e\xdc00";
    code = end_of(start_again("child start halves", 0, 0, 0));
    CHECK(code == 0, "start: names that are no UTF-8 (%lld)", code);
    extra_word = L"";
    SetEnvironmentVariableW(L"HALF", 0);

    HANDLE read, write;
    char said[400] = {0};
    DWORD got = 0;
    CreatePipe(&read, &write, 0, 4096);
    code = end_of(start_again("child start no-memory", 0, write, 0));
    CloseHandle(write);
    ReadFile(read, said, sizeof said - 1, &got, 0);
    CloseHandle(read);
    CHECK(code == 1 && strstr(said, "could not start"), "start: with no memory for it, it says so (%lld, %lu bytes said)", code, got);

    /* The stack's size in the header: the least and the most that a start takes, and the next ones outside. */
    static const struct { const char *word; int taken; } sizes[] = {
        {"child start stack=2097152", 1}, {"child start stack=0", 0}, {"child start stack=2097151", 0},
        {"child start stack=1073741825", 0},
    };
    for (int i = 0; i < 4; i++) {
        memset(said, 0, sizeof said);
        got = 0;
        CreatePipe(&read, &write, 0, 4096);
        code = end_of(start_again(sizes[i].word, 0, write, 0));
        CloseHandle(write);
        ReadFile(read, said, sizeof said - 1, &got, 0);
        CloseHandle(read);
        int told = strstr(said, "between 2 MiB and 1 GiB") != 0;
        CHECK(sizes[i].taken ? code == 0 && !told : code == 1 && told, "%s (%lld, %lu bytes said)", sizes[i].word, code, got);
    }
}

static void nul_cases(void) {
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    long long code = end_of(start_again("child nul -", nul, 0, 0));
    CloseHandle(nul);
    CHECK(code == 0, "nul: standard input from NUL (%lld)", code);
}

static void mark(const char *name, DWORD attributes) {
    wchar_t wide[64];
    MultiByteToWideChar(65001, 0, name, -1, wide, 64);
    SetFileAttributesW(exact(wide), attributes);
}

static DWORD marks(const char *name) {
    wchar_t wide[64];
    MultiByteToWideChar(65001, 0, name, -1, wide, 64);
    return GetFileAttributesW(exact(wide));
}

/* A file's mode doesn't stop Linux from removing or replacing its name, and Linux has no hidden files. */
static void mode_cases(void) {
    enter_case("f-modes");
    put_text("ro", "kept");
    CHECK(SYS(90, "ro", 0444, 0, 0, 0, 0) == 0 && (marks("ro") & FILE_ATTRIBUTE_READONLY), "modes: chmod 0444 makes a file read-only");
    CHECK(open_at(-100, "ro", 0x1) == -13 && open_at(-100, "ro", 0x241) == -13 && !strcmp(text_of("ro"), "kept"),
          "modes: which isn't opened for writing or cut");
    long long r = SYS(87, "ro", 0, 0, 0, 0, 0);
    CHECK(r == 0 && !strcmp(text_of("ro"), "<2>"), "modes: and is removed (%lld)", r);
    put_text("over", "old");
    put_text("new", "new");
    mark("over", FILE_ATTRIBUTE_READONLY);
    r = SYS(82, "new", "over", 0, 0, 0, 0);
    CHECK(r == 0 && !strcmp(text_of("over"), "new"), "modes: a rename replaces a read-only file (%lld)", r);
    SYS(83, "folder", 0755, 0, 0, 0, 0);
    mark("folder", FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY);
    r = SYS(84, "folder", 0, 0, 0, 0, 0);
    CHECK(r == 0, "modes: a read-only folder is removed (%lld)", r);
    SYS(83, "full", 0755, 0, 0, 0, 0);
    put_text("full/x", "x");
    mark("full", FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY);
    r = SYS(84, "full", 0, 0, 0, 0, 0);
    CHECK(r == -39 && !strcmp(text_of("full/x"), "x"), "modes: unless it isn't empty (%lld)", r);

    put_text("hidden", "old text");
    mark("hidden", FILE_ATTRIBUTE_HIDDEN);
    long long n = put_text("hidden", "new");
    CHECK(n == 3 && !strcmp(text_of("hidden"), "new") && (marks("hidden") & FILE_ATTRIBUTE_HIDDEN),
          "modes: a hidden file is created over, and stays hidden (%lld, %s)", n, text_of("hidden"));
    long long fd = open_at(-100, "hidden", 0x201);
    CHECK(fd >= 0 && !strcmp(text_of("hidden"), ""), "modes: and cut by O_TRUNC alone (%lld)", fd);
    SYS(3, fd, 0, 0, 0, 0, 0);
    put_text("system", "old");
    mark("system", FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN);
    CHECK(put_text("system", "s") == 1, "modes: so is a system file");
    fd = open_at(-100, "system", 0x200);
    char st[144];
    CHECK(fd >= 0 && SYS(5, fd, st, 0, 0, 0, 0) == 0 && *(long long *)(st + 48) == 0, "modes: O_TRUNC cuts a file that is opened for reading, as Linux does (%lld)", fd);
    SYS(3, fd, 0, 0, 0, 0, 0);
    fd = open_at(-100, "fresh", 0x241);
    CHECK(fd >= 0 && SYS(1, fd, "f", 1, 0, 0, 0) == 1, "modes: O_TRUNC makes a file that isn't there");
    SYS(3, fd, 0, 0, 0, 0, 0);
    leave_case("f-modes");
}

/* The numbers that std turns into its kinds of errors. */
static void errno_cases(void) {
    enter_case("f-errno");
    put_text("f", "abc");
    SYS(83, "d", 0755, 0, 0, 0, 0);
    put_text("d/inside", "x");
    char byte[8], st[144];
    long long fd = open_at(-100, "f", 0), r = SYS(1, fd, "z", 1, 0, 0, 0), p = SYS(18, fd, "z", 1, 0, 0, 0);
    CHECK(r == -9 && p == -9, "errno: write on a descriptor for reading is EBADF (%lld, %lld)", r, p);
    r = SYS(8, fd, -100, 1, 0, 0, 0);
    CHECK(r == -22, "errno: a seek before the start is EINVAL (%lld)", r);
    SYS(3, fd, 0, 0, 0, 0, 0);
    fd = open_at(-100, "f", 1);
    r = SYS(0, fd, byte, 1, 0, 0, 0);
    p = SYS(17, fd, byte, 1, 0, 0, 0);
    CHECK(r == -9 && p == -9, "errno: read on a descriptor for writing is EBADF (%lld, %lld)", r, p);
    SYS(3, fd, 0, 0, 0, 0, 0);
    int ends[2];
    SYS(22, ends, 0, 0, 0, 0, 0);
    r = SYS(0, ends[1], byte, 1, 0, 0, 0);
    p = SYS(1, ends[0], "z", 1, 0, 0, 0);
    CHECK(r == -9 && p == -9, "errno: so on the wrong end of a pipe (%lld, %lld)", r, p);
    SYS(3, ends[0], 0, 0, 0, 0, 0); SYS(3, ends[1], 0, 0, 0, 0, 0);

    long long opened = open_at(-100, "f/x", 0), made = open_at(-100, "f/x", 0x241), asked = SYS(4, "f/x", st, 0, 0, 0, 0);
    long long folder = SYS(83, "f/x/y", 0755, 0, 0, 0, 0), removed = SYS(87, "f/x", 0, 0, 0, 0, 0), listed = open_at(-100, "f/x", 0x10000);
    CHECK(opened == -20 && made == -20 && asked == -20 && folder == -20 && removed == -20 && listed == -20,
          "errno: a path through a file is ENOTDIR (%lld, %lld, %lld, %lld, %lld, %lld)", opened, made, asked, folder, removed, listed);
    r = SYS(82, "f", "f/x", 0, 0, 0, 0);
    p = SYS(82, "f/x", "g", 0, 0, 0, 0);
    CHECK(r == -20 && p == -20, "errno: in either name of a rename (%lld, %lld)", r, p);
    opened = open_at(-100, "none/x", 0); made = open_at(-100, "none/x", 0x241); r = SYS(82, "none", "g", 0, 0, 0, 0);
    CHECK(opened == -2 && made == -2 && r == -2, "errno: and a folder that isn't there is ENOENT still (%lld, %lld, %lld)", opened, made, r);
    r = SYS(82, "d", "f", 0, 0, 0, 0);
    p = SYS(82, "f", "d", 0, 0, 0, 0);
    CHECK(r == -20 && p == -21, "errno: a folder over a file is ENOTDIR, a file over a folder EISDIR (%lld, %lld)", r, p);
    CHECK(!strcmp(text_of("f"), "abc") && !strcmp(text_of("d/inside"), "x"), "errno: and both stay as they were (%s, %s)", text_of("f"), text_of("d/inside"));
    leave_case("f-errno");
}

/* Names that Linux has and Windows doesn't, which std uses: the program's own link and the folder for temporary files. */
static void linux_name_cases(void) {
    enter_case("f-linux");
    char self[600] = {0}, st[144], cut[8] = {0};
    long long n = SYS(89, "/proc/self/exe", self, sizeof self - 1, 0, 0, 0), m = SYS(267, -100, "/proc/self/exe", cut, 4, 0, 0);
    CHECK(n > 12 && self[0] == '/' && !strcmp(self + n - 11, "harness.exe") && SYS(4, self, st, 0, 0, 0, 0) == 0 && m == 4 && !memcmp(cut, self, 4),
          "linux: /proc/self/exe is this program (%lld, %s)", n, self);
    put_text("plain", "x");
    CHECK(SYS(89, "plain", self, 100, 0, 0, 0) == -22, "linux: another file is no link");

    static wchar_t was[1000], temp[1100];
    GetEnvironmentVariableW(L"TMP", was, 1000);
    GetCurrentDirectoryW(1000, temp);
    wcscat(temp, L"\\t");
    CreateDirectoryW(temp, 0);
    SetEnvironmentVariableW(L"TMP", temp);
    long long wrote = put_text("/tmp/made", "there"), kind = SYS(4, "/tmp", st, 0, 0, 0, 0);
    CHECK(wrote == 5 && kind == 0 && (*(unsigned *)(st + 24) & 0170000) == 0040000 && on_disk(L"t\\made") && !strcmp(text_of("/tmp/made"), "there"),
          "linux: /tmp is the user's folder for temporary files (%lld, %lld)", wrote, kind);
    CHECK(put_text("/tmpnot/x", "x") == -2 && !on_disk(L"t\\x"), "linux: /tmpnot is not");
    SYS(87, "/tmp/made", 0, 0, 0, 0, 0);
    SetEnvironmentVariableW(L"TMP", was);
    leave_case("f-linux");
}

/* A name that no UTF-8 spells, half of a pair alone, is listed as bytes that open it again. */
static void surrogate_cases(void) {
    enter_case("f-half");
    HANDLE h = CreateFileW(exact(L"a\xd800z"), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    DWORD put = 0;
    WriteFile(h, "half", 4, &put, 0);
    CloseHandle(h);
    char listed[64] = {0};
    static char entries[2048];
    long long dir = open_at(-100, ".", 0x10000), n = SYS(217, dir, entries, sizeof entries, 0, 0, 0);
    for (long long at = 0; at < n; at += *(unsigned short *)(entries + at + 16))
        if (entries[at + 19] == 'a') snprintf(listed, sizeof listed, "%s", entries + at + 19);
    SYS(3, dir, 0, 0, 0, 0, 0);
    CHECK(!strcmp(listed, "a\xed\xa0\x80z") && !strcmp(text_of(listed), "half"), "halves: a listed name opens its file (%s)", text_of(listed));
    CHECK(put_text("b\xed\xb0\x80", "low") == 3 && on_disk(L"b\xdc00"), "halves: and such a name makes that file");
    CHECK(put_text("p\xf0\x9d\x84\x9e", "pair") == 4 && on_disk(L"p\xd834\xdd1e"), "halves: a whole pair is one character");
    long long twice = open_at(-100, "q\xed\xa0\xb4\xed\xb4\x9e", 0x241), long_way = open_at(-100, "q\xc0\xaf", 0x241), bad = open_at(-100, "q\xff", 0x241);
    CHECK(twice == -22 && long_way == -22 && bad == -22, "halves: two halves for a pair, an overlong form and stray bytes are no names (%lld, %lld, %lld)", twice, long_way, bad);
    leave_case("f-half");
}

static BOOL WINAPI full_disk(HANDLE h) {
    (void)h;
    SetLastError(ERROR_DISK_FULL);
    return FALSE;
}

/* A write that the disk refuses is told. */
static void flush_cases(void) {
    enter_case("f-flush");
    put_text("f", "x");
    SYS(83, "d", 0755, 0, 0, 0, 0);
    long long reads = open_at(-100, "f", 0), folder = open_at(-100, "d", 0x10000), writes = open_at(-100, "f", 1);
    long long a = SYS(74, writes, 0, 0, 0, 0, 0), b = SYS(74, reads, 0, 0, 0, 0, 0), c = SYS(74, folder, 0, 0, 0, 0, 0);
    CHECK(a == 0 && b == 0 && c == 0, "flush: a file open for writing or reading, and a folder (%lld, %lld, %lld)", a, b, c);
    int slot = iat_slot("FlushFileBuffers");
    uint64_t real = iat[slot];
    iat[slot] = (uint64_t)full_disk;
    a = SYS(74, writes, 0, 0, 0, 0, 0);
    b = SYS(75, writes, 0, 0, 0, 0, 0);
    iat[slot] = real;
    CHECK(a == -28 && b == -28, "flush: fsync and fdatasync say that the disk is full (%lld, %lld)", a, b);
    SYS(3, reads, 0, 0, 0, 0, 0); SYS(3, folder, 0, 0, 0, 0, 0); SYS(3, writes, 0, 0, 0, 0, 0);
    leave_case("f-flush");
}

static LPVOID WINAPI no_commit(LPVOID at, SIZE_T size, DWORD type, DWORD protect) {
    if (type == MEM_COMMIT) return 0;
    return VirtualAlloc(at, size, type, protect);
}

/* madvise gives the pages back and takes them again: if it can't, they can't be touched, and it says so. */
static void advise_cases(void) {
    long long at = SYS(9, 0, 1 << 20, 3, 0x22, -1, 0);
    int slot = iat_slot("VirtualAlloc");
    uint64_t real = iat[slot];
    long long good = SYS(28, at, 65536, 4, 0, 0, 0);
    iat[slot] = (uint64_t)no_commit;
    long long bad = SYS(28, at, 65536, 4, 0, 0, 0);
    iat[slot] = real;
    CHECK(good == 0 && bad == -12, "advise: pages that can't be taken again are an error (%lld, %lld)", good, bad);
    SYS(11, at, 1 << 20, 0, 0, 0, 0);
}

static void fault_cases(void) {
    names_cases();
    append_cases();
    start_cases();
    nul_cases();
    mode_cases();
    errno_cases();
    linux_name_cases();
    surrogate_cases();
    flush_cases();
    advise_cases();
}
