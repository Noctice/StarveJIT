// Crashes only this disposable executable. No game, Steam or user files.
#include <windows.h>
#include <dbghelp.h>
#include <cstdio>
#include <string>

static bool unsupported_flags;

static LONG WINAPI write_dump(EXCEPTION_POINTERS *error)
{
    auto f = CreateFileW(L"donotstarvetogether_client.dmp", GENERIC_WRITE, 0,
        nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), error, FALSE};
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
        MiniDumpWithThreadInfo, &info, nullptr, nullptr);
    if (unsupported_flags) {
        // Mark a small test file as a full dump without collecting any heap.
        DWORD written;
        ULONG64 flags = MiniDumpWithFullMemory;
        SetFilePointer(f, offsetof(MINIDUMP_HEADER, Flags), nullptr, FILE_BEGIN);
        WriteFile(f, &flags, sizeof(flags), &written, nullptr);
    }
    CloseHandle(f);
    return EXCEPTION_EXECUTE_HANDLER;
}

__declspec(noinline) void test_access_violation(volatile int *target)
{
    *target = 1;
}

// Keep a real caller on the stack in optimized builds for symbolication tests.
__declspec(noinline) int test_native_caller(volatile int *target)
{
    test_access_violation(target);
    return *target;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    if (getchar() == EOF) return 3;
    const std::string mode = argv[1];
    if (mode == "startup") return 42;
    if (mode == "hang") {
        // Tiny non-activating test window with a deliberately stalled message loop.
        CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"SJTest",
            WS_POPUP | WS_VISIBLE, -100, -100, 1, 1, nullptr, nullptr, nullptr, nullptr);
        Sleep(3500);
    }
    unsupported_flags = mode == "unsupported";
    if (mode == "av" || mode == "divide" || unsupported_flags) {
        SetUnhandledExceptionFilter(write_dump);
        if (mode == "av" || unsupported_flags) return test_native_caller(nullptr);
        else RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    }
    if (mode == "nodump") return static_cast<int>(EXCEPTION_ACCESS_VIOLATION);
    return 0;
}
