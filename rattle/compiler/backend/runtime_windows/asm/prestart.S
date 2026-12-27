# Changed in a fork of github.com/qubitpage/rattle-windows: see NOTICE.
# Rattle Windows runtime: the process's first instructions. Windows calls the entry point with
# rsp = 8 mod 16. The Rattle prefix has put in rcx the address of the runtime's cell (16 bytes:
# emu.c's state and the TLS index), which the import address table follows.
#
# It keeps the Windows stack for system calls (its top in a TLS slot, see dispatch.S), allocates the
# Rattle main stack, and lays out at its top what Linux gives a new process: argc, the arguments,
# a null, the environment, a null, an empty auxiliary vector, and the strings, followed by a copy of
# the program's path. Then it falls through to the Linux start code, which follows this blob.

        .intel_syntax noprefix
        .include "offsets.inc"

        # The size of the main stack is SizeOfStackReserve in the program's own PE header, which the linker writes and
        # a tool can change in a copy. All of it is committed, so that nothing probes it. It holds STRINGS_BYTES and at
        # least as much stack again.
        .set MOST_STACK_BYTES, 0x40000000   # 1 GiB
        .set STRINGS_BYTES, 0x100000        # the top holds the strings: 1 MiB, or as much as they need
        .set ABOVE_PATH, 9216 + 8192        # what Linux's start assumes, and some
        .set CP_UTF8, 65001

        # The frame, from rsp after the setup.
        .set F_ARGC, 0x40
        .set F_ENV, 0x48
        .set F_ENVC, 0x50
        .set F_LIMIT, 0x58
        .set F_BYTES, 0x68                  # what the strings need

        .text
        .globl prestart
prestart:
        lea     r15, [rcx+16]
        and     rsp, -16
        sub     rsp, 0x40
        xor     eax, eax
        mov     [rsp], rax
        mov     [rsp+8], rax
        mov     [rsp+16], rax
        mov     [rsp+24], rax
        mov     rbx, rsp                    # the thread's block
        sub     rsp, 0x80
        call    [r15+IAT_TlsAlloc]
        cmp     eax, 64                     # only the TEB's own 64 slots are read directly
        jae     failed
        mov     [r15-8], rax
        mov     gs:[rax*8+0x1480], rbx

        # The compiler makes code for x86-64-v3. An older processor would stop at some instruction with
        # nothing said, so it is told here.
        mov     rbp, rbx
        xor     eax, eax
        cpuid
        cmp     eax, 7
        jb      old_processor
        mov     eax, 1
        cpuid
        and     ecx, 0x38c01000             # FMA, MOVBE, POPCNT, OSXSAVE, AVX, F16C
        cmp     ecx, 0x38c01000
        jne     old_processor
        xor     ecx, ecx
        xgetbv
        and     eax, 6                      # Windows keeps the wide registers
        cmp     eax, 6
        jne     old_processor
        mov     eax, 7
        xor     ecx, ecx
        cpuid
        and     ebx, 0x128                  # BMI1, AVX2, BMI2
        cmp     ebx, 0x128
        jne     old_processor
        mov     eax, 0x80000001
        cpuid
        test    ecx, 0x20                   # LZCNT
        jz      old_processor
        mov     rbx, rbp

        mov     ecx, 0x8003                 # no error dialogs: a crash just ends the process
        call    [r15+IAT_SetErrorMode]

        call    [r15+IAT_GetCommandLineW]
        mov     rcx, rax
        lea     rdx, [rsp+F_ARGC]
        mov     dword ptr [rdx], 0
        call    [r15+IAT_CommandLineToArgvW]
        mov     r14, rax                    # the arguments, as UTF-16
        test    rax, rax
        jz      failed                      # never a part of what the program was given
        call    [r15+IAT_GetEnvironmentStringsW]
        mov     [rsp+F_ENV], rax
        test    rax, rax
        jz      failed
        xor     ecx, ecx                    # count the variables
2:      cmp     word ptr [rax], 0
        je      3f
        inc     rcx
4:      add     rax, 2
        cmp     word ptr [rax-2], 0
        jne     4b
        jmp     2b
3:      mov     [rsp+F_ENVC], rcx

        mov     qword ptr [rsp+F_BYTES], 0
        xor     esi, esi                    # the arguments
12:     movsxd  rax, dword ptr [rsp+F_ARGC]
        cmp     rsi, rax
        jae     13f
        mov     rcx, [r14+rsi*8]
        call    measure
        inc     rsi
        jmp     12b
13:     cmp     dword ptr [rsp+F_ARGC], 0   # the program's path comes twice
        je      14f
        mov     rcx, [r14]
        call    measure
14:     mov     rcx, [rsp+F_ENV]            # the variables
        mov     rsi, [rsp+F_ENVC]
15:     test    rsi, rsi
        jz      16f
        mov     [rsp+0x60], rcx
        call    measure
        mov     rcx, [rsp+0x60]
17:     add     rcx, 2
        cmp     word ptr [rcx-2], 0
        jne     17b
        dec     rsi
        jmp     15b
16:     mov     rax, [rsp+F_BYTES]
        add     rax, 0x1ffff                # and 64 KiB to spare, rounded up to 64 KiB
        and     rax, -0x10000
        mov     ecx, STRINGS_BYTES
        cmp     rax, rcx
        cmovb   rax, rcx
        mov     rsi, rax
        mov     rax, gs:[0x60]              # the process's block, then where its image begins
        mov     rax, [rax+0x10]
        mov     ecx, [rax+0x3c]             # where the PE header begins in it
        mov     rdi, [rax+rcx+0x60]         # SizeOfStackReserve
        cmp     rdi, 2 * STRINGS_BYTES
        jb      stack_size
        cmp     rdi, MOST_STACK_BYTES
        ja      stack_size
        add     rsi, rdi
        sub     rsi, STRINGS_BYTES          # the whole stack

        xor     ecx, ecx
        mov     rdx, rsi
        mov     r8d, 0x3000                 # MEM_COMMIT | MEM_RESERVE
        mov     r9d, 4                      # PAGE_READWRITE
        call    [r15+IAT_VirtualAlloc]
        test    rax, rax
        jz      failed
        mov     r12, rax                    # the stack's lowest address
        lea     r13, [rax+rdi-STRINGS_BYTES]            # where the next string goes
        lea     rax, [rax+rsi-ABOVE_PATH]
        mov     [rsp+F_LIMIT], rax          # the strings end before this

        # The pointers go just below the strings: argc, the arguments and a null, the variables and
        # a null, and two nulls for the auxiliary vector.
        movsxd  rax, dword ptr [rsp+F_ARGC]
        add     rax, [rsp+F_ENVC]
        add     rax, 5
        shl     rax, 3
        mov     rbp, r13
        sub     rbp, rax
        and     rbp, -16                    # the Linux stack pointer
        mov     rdi, rbp                    # where the next pointer goes
        movsxd  rax, dword ptr [rsp+F_ARGC]
        mov     [rdi], rax
        add     rdi, 8

        xor     esi, esi                    # the arguments
5:      movsxd  rax, dword ptr [rsp+F_ARGC]
        cmp     rsi, rax
        jae     6f
        mov     rcx, [r14+rsi*8]
        call    convert
        inc     rsi
        jmp     5b
6:      mov     qword ptr [rdi], 0
        add     rdi, 8

        mov     rcx, [rsp+F_ENV]            # the variables
        mov     rsi, [rsp+F_ENVC]
7:      test    rsi, rsi
        jz      9f
        mov     [rsp+0x60], rcx
        call    convert
        mov     rcx, [rsp+0x60]
8:      add     rcx, 2
        cmp     word ptr [rcx-2], 0
        jne     8b
        dec     rsi
        jmp     7b
9:      xor     eax, eax
        mov     [rdi], rax
        mov     [rdi+8], rax                # AT_NULL
        mov     [rdi+16], rax

        # A copy of the program's path follows the last string, as Linux puts it there.
        test    r14, r14
        jz      10f
        cmp     dword ptr [rsp+F_ARGC], 0
        je      10f
        mov     rcx, [r14]
        lea     rdi, [rsp+0x70]             # a scratch slot takes the unwanted pointer
        call    convert
        jmp     11f
10:     mov     byte ptr [r13], 0
        inc     r13
11:
        # getrlimit(RLIMIT_STACK) will give all of the stack below where Linux's start puts its top.
        lea     rax, [r13+9216]
        and     rax, -4096
        sub     rax, r12
        sub     rax, 8192
        mov     [rbx+16], rax

        mov     rsp, rbp
        xor     eax, eax
        xor     ecx, ecx
        xor     edx, edx
        jmp     linux_start

# Adds to F_BYTES what the UTF-16 string at rcx takes as UTF-8. Keeps rbx, rsi, rdi, rbp and r12-r15.
measure:
        xor     r8d, r8d
        call    encode
        add     [rsp+0x08+F_BYTES], rax
        ret

# Converts the UTF-16 string at rcx to UTF-8 at r13, stores its address at rdi and advances both.
# Keeps rbx, rsi, rdi (moved on), rbp and r12-r15.
convert:
        mov     [rdi], r13
        add     rdi, 8
        mov     r8, r13
        mov     r9, [rsp+0x08+F_LIMIT]
        call    encode
        test    rax, rax
        jz      broken
        add     r13, rax
        ret
broken:
        add     rsp, 8                      # out of the helper's frame
        jmp     failed

# Writes the UTF-16 string at rcx, with its zero, as UTF-8 at r8, up to r9; with r8 = 0 it only counts. Returns the
# count in rax, or 0 when there is no room. A half of a surrogate pair without its other half becomes the three bytes
# that its value takes, as in the names of files (emu.c): Windows' own conversion puts U+FFFD there, and the argument
# then names something else. Uses rcx, rdx, r8, r10 and r11.
encode:
        xor     eax, eax
1:      movzx   edx, word ptr [rcx]
        add     rcx, 2
        mov     r10d, edx
        and     r10d, 0xfc00
        cmp     r10d, 0xd800
        jne     2f
        movzx   r10d, word ptr [rcx]
        sub     r10d, 0xdc00
        cmp     r10d, 0x3ff
        ja      2f                          # a high half alone
        sub     edx, 0xd800
        shl     edx, 10
        lea     edx, [rdx+r10+0x10000]
        add     rcx, 2
2:      mov     r10d, 1                     # how many bytes the character takes
        cmp     edx, 0x80
        jb      3f
        inc     r10d
        cmp     edx, 0x800
        jb      3f
        inc     r10d
        cmp     edx, 0x10000
        jb      3f
        inc     r10d
3:      add     rax, r10
        test    r8, r8
        jz      6f
        lea     r11, [r8+r10]
        cmp     r11, r9
        ja      7f
        push    r10
4:      cmp     r10d, 1                     # the bytes after the first, from the last
        je      5f
        dec     r10d
        mov     r11d, edx
        and     r11b, 0x3f
        or      r11b, 0x80
        mov     [r8+r10], r11b
        shr     edx, 6
        jmp     4b
5:      pop     r10
        lea     r11, [rip+first_marks]
        or      dl, [r11+r10-1]
        mov     [r8], dl
        add     r8, r10
6:      test    edx, edx                    # the zero is the only character that gives a zero
        jnz     1b
        ret
7:      xor     eax, eax
        ret
first_marks:
        .byte   0, 0xc0, 0xe0, 0xf0

failed:
        lea     rsi, [rip+failed_text]
        mov     edi, offset failed_text_end - failed_text
        lea     rax, [rip+failed_title]
        mov     ebx, 1
        jmp     say
stack_size:
        lea     rsi, [rip+size_text]
        mov     edi, offset size_text_end - size_text
        lea     rax, [rip+failed_title]
        mov     ebx, 1
        jmp     say
old_processor:
        lea     rsi, [rip+old_text]
        mov     edi, offset old_text_end - old_text
        lea     rax, [rip+old_title]
        mov     ebx, 0xc000001d             # STATUS_ILLEGAL_INSTRUCTION, as it would have ended
# Says the text at rsi, edi bytes and a zero, on standard error, or in a message box with the title at rax if there is
# none. Then the process ends with ebx.
say:
        mov     [rsp+F_ENV], rax
        mov     ecx, -12                    # STD_ERROR_HANDLE
        call    [r15+IAT_GetStdHandle]
        lea     rcx, [rax-1]
        cmp     rcx, -3                     # neither 0 nor -1
        ja      1f
        mov     rcx, rax
        mov     rdx, rsi
        mov     r8d, edi
        lea     r9, [rsp+F_ARGC]
        mov     qword ptr [rsp+0x20], 0
        call    [r15+IAT_WriteFile]
        jmp     2f
1:      lea     rcx, [rip+old_user32]
        call    [r15+IAT_LoadLibraryA]
        test    rax, rax
        jz      2f
        mov     rcx, rax
        lea     rdx, [rip+old_box]
        call    [r15+IAT_GetProcAddress]
        test    rax, rax
        jz      2f
        xor     ecx, ecx
        mov     rdx, rsi
        mov     r8, [rsp+F_ENV]
        mov     r9d, 0x10                   # MB_ICONERROR
        call    rax
2:      mov     ecx, ebx
        call    [r15+IAT_ExitProcess]
        ud2
failed_text:
        .ascii  "This program could not start: there is no memory for its stack, arguments and environment.\r\n"
failed_text_end:
        .byte   0
failed_title:   .asciz "The program can't start"
size_text:
        .ascii  "This program could not start: the size of its stack in its header is not between 2 MiB and 1 GiB.\r\n"
size_text_end:
        .byte   0
old_text:
        .ascii  "This program needs a newer processor, one with AVX2: Intel Core from 2013 on, or AMD Ryzen.\r\n"
old_text_end:
        .byte   0
old_user32:     .asciz "user32.dll"
old_box:        .asciz "MessageBoxA"
old_title:      .asciz "This PC can't run the program"

linux_start:
