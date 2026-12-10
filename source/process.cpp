#include "process.h"
#include "error.h"
#include "text.h"
#include "utility.h"



//~ Windows
#if TOOL_WINDOWS

#include <Windows.h>
#include <TlHelp32.h>

//~ Unix
#elif TOOL_UNIX

#if TOOL_APPLE
#include <libproc.h>
#else
#include <dirent.h>
#include <stdio.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

#endif



namespace Tool
{
#if TOOL_WINDOWS

    //- Windows

    // Longest command line Windows takes, in UTF-16 units, terminator included
    static constexpr u32 CommandLineCapacity = 32768;
    static constexpr u32 DirectoryCapacity = 1024;
    static constexpr u32 InputPipeSize = 1 << 20; // Bytes a piped input holds before a write waits, a suggestion to Windows

    // Appends one UTF-8 argument, quoted as programs parse their command lines: backslashes count only before a
    // quote, where each is doubled. False if it doesn't fit or isn't valid.
    static b8 CommandLineAppend(wchar_t* line, u32* length, const c8* argument, b8 path)
    {
        i32 size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, argument, -1, nullptr, 0);
        if (size <= 0 || (u32)size >= CommandLineCapacity)
            return false;

        wchar_t* wide = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, (u64)size * sizeof(wchar_t));
        if (wide == nullptr)
            return false;
        MultiByteToWideChar(CP_UTF8, 0, argument, -1, wide, size);

        u32 at = *length;
        b8 fits = true;
        auto put = [&](wchar_t c)
        {
            if (at + 1 >= CommandLineCapacity)
                fits = false;
            else
                line[at++] = c;
        };

        // Plain arguments stay unquoted, as some programs, such as cmd, read the line themselves
        b8 quote = wide[0] == 0;
        for (const wchar_t* c = wide; *c != 0; c++)
        {
            if (*c == L' ' || *c == L'\t' || *c == L'"')
                quote = true;
        }

        if (at > 0)
            put(L' ');
        if (quote)
            put(L'"');

        u32 backslashes = 0;
        for (const wchar_t* c = wide; *c != 0; c++)
        {
            wchar_t character = (path && *c == L'/') ? L'\\' : *c;

            if (character == L'\\')
            {
                backslashes++;
            }
            else
            {
                u32 repeat = character == L'"' ? backslashes * 2 + 1 : backslashes;
                for (u32 i = 0; i < repeat; i++)
                    put(L'\\');
                backslashes = 0;
                put(character);
            }
        }

        for (u32 i = 0; i < (quote ? backslashes * 2 : backslashes); i++)
            put(L'\\');
        if (quote)
            put(L'"');

        HeapFree(GetProcessHeap(), 0, wide);

        if (fits)
            *length = at;
        return fits;
    }

    // How much of an environment entry is its name: up to its '=', past a first one, as Windows' own "=C:=C:\" has
    static i32 EnvironmentNameSize(const wchar_t* entry)
    {
        i32 size = entry[0] == L'=' ? 1 : 0;
        while (entry[size] != 0 && entry[size] != L'=')
            size++;
        return size;
    }

    // The environment block a program started with 'changes' gets, as ProcessStart says, or null where it can't be made,
    // recorded as the error. Freed with HeapFree.
    static wchar_t* EnvironmentMake(const c8* const* changes, u32 count)
    {
        // The changes, wide, one after another, each terminated
        u64 changesSize = 0;
        for (u32 i = 0; i < count; i++)
        {
            i32 size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, changes[i], -1, nullptr, 0);
            if (size <= 1)
            {
                TOOL_FAIL("Unusable environment variable: %.64s", changes[i]);
                return nullptr;
            }
            changesSize += (u64)size;
        }
        wchar_t* wide = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, (changesSize + 1) * sizeof(wchar_t));
        if (wide == nullptr)
        {
            TOOL_FAIL("Out of memory for an environment");
            return nullptr;
        }
        u64 at = 0;
        for (u32 i = 0; i < count; i++)
            at += (u64)MultiByteToWideChar(CP_UTF8, 0, changes[i], -1, wide + at, (i32)(changesSize - at));

        wchar_t* own = GetEnvironmentStringsW();
        if (own == nullptr)
        {
            HeapFree(GetProcessHeap(), 0, wide);
            TOOL_FAIL("Could not read the environment (error %lu)", GetLastError());
            return nullptr;
        }
        u64 ownSize = 0;
        while (own[ownSize] != 0)
            ownSize += (u64)lstrlenW(own + ownSize) + 1;

        // This program's own, but for the names changed, then what is set, ending in an empty entry
        wchar_t* block = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, (ownSize + changesSize + 2) * sizeof(wchar_t));
        if (block == nullptr)
        {
            FreeEnvironmentStringsW(own);
            HeapFree(GetProcessHeap(), 0, wide);
            TOOL_FAIL("Out of memory for an environment");
            return nullptr;
        }
        at = 0;
        for (const wchar_t* entry = own; *entry != 0; entry += lstrlenW(entry) + 1)
        {
            b8 changed = false;
            for (const wchar_t* change = wide; change < wide + changesSize && !changed; change += lstrlenW(change) + 1)
                changed = CompareStringOrdinal(entry, EnvironmentNameSize(entry), change, EnvironmentNameSize(change), TRUE) == CSTR_EQUAL;
            if (!changed)
            {
                u64 size = (u64)lstrlenW(entry) + 1;
                CopyMemory(block + at, entry, size * sizeof(wchar_t));
                at += size;
            }
        }
        for (const wchar_t* change = wide; change < wide + changesSize; change += lstrlenW(change) + 1)
        {
            if (change[EnvironmentNameSize(change)] == L'=')
            {
                u64 size = (u64)lstrlenW(change) + 1;
                CopyMemory(block + at, change, size * sizeof(wchar_t));
                at += size;
            }
        }
        block[at] = 0;
        block[at + 1] = 0;

        FreeEnvironmentStringsW(own);
        HeapFree(GetProcessHeap(), 0, wide);
        return block;
    }

    b8 ProcessStart(Process* process, const c8* const* arguments, u32 argumentCount, const c8* directory, b8 inputPiped, const c8* const* environment, u32 environmentCount)
    {
        *process = {};

        if (argumentCount == 0)
            return TOOL_FAIL("No program to start");

        wchar_t* block = nullptr;
        if (environment != nullptr)
        {
            block = EnvironmentMake(environment, environmentCount);
            if (block == nullptr)
                return false;
        }
        TOOL_DEFER(if (block != nullptr) HeapFree(GetProcessHeap(), 0, block));

        wchar_t* line = (wchar_t*)HeapAlloc(GetProcessHeap(), 0, CommandLineCapacity * sizeof(wchar_t));
        if (line == nullptr)
            return TOOL_FAIL("Out of memory for a command line");

        u32 length = 0;
        line[0] = 0;
        for (u32 i = 0; i < argumentCount; i++)
        {
            if (!CommandLineAppend(line, &length, arguments[i], i == 0))
            {
                HeapFree(GetProcessHeap(), 0, line);
                return TOOL_FAIL("Could not make a command line for %.64s", arguments[0]);
            }
        }
        line[length] = 0;

        wchar_t wideDirectory[DirectoryCapacity];
        if (directory != nullptr)
        {
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, directory, -1, wideDirectory, DirectoryCapacity) <= 0)
            {
                HeapFree(GetProcessHeap(), 0, line);
                return TOOL_FAIL("Unusable directory: %.64s", directory);
            }

            for (wchar_t* c = wideDirectory; *c != 0; c++)
            {
                if (*c == L'/')
                    *c = L'\\';
            }
        }

        // Only the program gets the write end, so the read ends once it, and whatever it started, has gone
        SECURITY_ATTRIBUTES inherit = {};
        inherit.nLength = sizeof(inherit);
        inherit.bInheritHandle = TRUE;

        HANDLE read = nullptr;
        HANDLE write = nullptr;
        if (!CreatePipe(&read, &write, &inherit, 0))
        {
            HeapFree(GetProcessHeap(), 0, line);
            return TOOL_FAIL("Could not create a pipe (error %lu)", GetLastError());
        }
        SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);

        // Its input: nothing, or a pipe whose write end only this program holds, so the program sees its end once closed here
        HANDLE input = nullptr;
        HANDLE feed = nullptr;
        if (inputPiped)
        {
            if (!CreatePipe(&input, &feed, &inherit, InputPipeSize))
            {
                DWORD error = GetLastError();
                CloseHandle(read);
                CloseHandle(write);
                HeapFree(GetProcessHeap(), 0, line);
                return TOOL_FAIL("Could not create a pipe (error %lu)", error);
            }
            SetHandleInformation(feed, HANDLE_FLAG_INHERIT, 0);
        }
        else
        {
            input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
        }

        // Handles are named one by one, so other processes being started at the same time don't catch this pipe
        HANDLE inherited[2] = { write, input };
        u64 attributeSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
        LPPROC_THREAD_ATTRIBUTE_LIST attributes = (LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(), 0, attributeSize);

        b8 started = false;
        PROCESS_INFORMATION information = {};
        if (attributes != nullptr && InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize))
        {
            UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr, nullptr);

            STARTUPINFOEXW startup = {};
            startup.StartupInfo.cb = sizeof(startup);
            startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
            startup.StartupInfo.hStdInput = input;
            startup.StartupInfo.hStdOutput = write;
            startup.StartupInfo.hStdError = write;
            startup.lpAttributeList = attributes;

            // Suspended until it is in its job, so nothing it starts escapes it
            started = CreateProcessW(nullptr, line, nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, block,
                                     directory != nullptr ? wideDirectory : nullptr, &startup.StartupInfo, &information) != 0;
            DeleteProcThreadAttributeList(attributes);
        }

        DWORD error = GetLastError();

        if (attributes != nullptr)
            HeapFree(GetProcessHeap(), 0, attributes);
        HeapFree(GetProcessHeap(), 0, line);
        CloseHandle(write);
        CloseHandle(input);

        if (!started)
        {
            CloseHandle(read);
            if (feed != nullptr)
                CloseHandle(feed);
            return TOOL_FAIL("Could not start %.64s (error %lu)", arguments[0], error);
        }

        // Without a job, as where this program's own job forbids one inside it, killing ends the program alone
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job != nullptr && !AssignProcessToJobObject(job, information.hProcess))
        {
            CloseHandle(job);
            job = nullptr;
        }
        ResumeThread(information.hThread);
        CloseHandle(information.hThread);

        process->handle = (u64)information.hProcess;
        process->output = (u64)read;
        process->input = (u64)feed;
        process->group = (u64)job;
        return true;
    }

    b8 ProcessWrite(Process* process, const void* source, u64 size)
    {
        if (process->input == 0)
            return TOOL_FAIL("The program's input isn't piped, or was closed");

        const u8* at = (const u8*)source;
        while (size > 0)
        {
            DWORD part = size > 0x40000000 ? 0x40000000 : (DWORD)size;
            DWORD written = 0;
            if (!WriteFile((HANDLE)process->input, at, part, &written, nullptr))
            {
                // The program's end, or its closing its input, seen from a pipe
                DWORD error = GetLastError();
                if (error == ERROR_NO_DATA || error == ERROR_BROKEN_PIPE)
                    return TOOL_FAIL("The program stopped reading its input");
                return TOOL_FAIL("Could not write to a process (error %lu)", error);
            }
            at += written;
            size -= written;
        }
        return true;
    }

    void ProcessInputClose(Process* process)
    {
        if (process->input != 0)
            CloseHandle((HANDLE)process->input);
        process->input = 0;
    }

    b8 ProcessRead(Process* process, void* destination, u64 capacity, u64* outRead)
    {
        *outRead = 0;

        DWORD size = capacity > 0x7FFFFFFF ? 0x7FFFFFFF : (DWORD)capacity;
        DWORD read = 0;
        if (!ReadFile((HANDLE)process->output, destination, size, &read, nullptr))
        {
            // The program's end, seen from a pipe
            if (GetLastError() == ERROR_BROKEN_PIPE)
                return true;

            return TOOL_FAIL("Could not read from a process (error %lu)", GetLastError());
        }

        *outRead = read;
        return true;
    }

    b8 ProcessWait(Process* process, i32* outExitCode)
    {
        if (WaitForSingleObject((HANDLE)process->handle, INFINITE) != WAIT_OBJECT_0)
            return TOOL_FAIL("Could not wait for a process (error %lu)", GetLastError());

        DWORD code = 0;
        if (!GetExitCodeProcess((HANDLE)process->handle, &code))
            return TOOL_FAIL("Could not read a process's exit code (error %lu)", GetLastError());

        *outExitCode = (i32)code;
        return true;
    }

    void ProcessKill(Process* process)
    {
        if (process->group != 0)
            TerminateJobObject((HANDLE)process->group, 1);
        else if (process->handle != 0)
            TerminateProcess((HANDLE)process->handle, 1);
    }

    void ProcessClose(Process* process)
    {
        ProcessInputClose(process);
        if (process->output != 0)
            CloseHandle((HANDLE)process->output);
        if (process->handle != 0)
            CloseHandle((HANDLE)process->handle);
        if (process->group != 0)
            CloseHandle((HANDLE)process->group);

        *process = {};
    }

    u32 ProcessCurrentId()
    {
        return GetCurrentProcessId();
    }

    b8 ProcessRunning(const c8* name)
    {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return false;

        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        b8 found = false;
        for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry))
        {
            c8 file[MAX_PATH * 3];
            if (WideCharToMultiByte(CP_UTF8, 0, entry.szExeFile, -1, file, sizeof(file), nullptr, nullptr) > 0)
                found = S8EqualIgnoreCase(S8(file), S8(name));
        }
        CloseHandle(snapshot);
        return found;
    }

#elif TOOL_UNIX && !TOOL_WEB

    //- Unix

    // Stored in Process::output, as 0 means none
    static constexpr u64 DescriptorOffset = 1;

    // How much of an environment entry is its name: up to its '='
    static u64 EnvironmentNameSize(const c8* entry)
    {
        const c8* equals = strchr(entry, '=');
        return equals != nullptr ? (u64)(equals - entry) : strlen(entry);
    }

    // The environment a program started with 'changes' gets, as ProcessStart says, pointing into this program's and the
    // changes, made before forking, as the child may only assign it. Null where it can't be made. Freed with free.
    static c8** EnvironmentMake(const c8* const* changes, u32 count)
    {
        u64 own = 0;
        while (environ[own] != nullptr)
            own++;
        c8** list = (c8**)malloc((own + count + 1) * sizeof(c8*));
        if (list == nullptr)
            return nullptr;

        u64 at = 0;
        for (u64 i = 0; i < own; i++)
        {
            b8 changed = false;
            u64 size = EnvironmentNameSize(environ[i]);
            for (u32 c = 0; c < count && !changed; c++)
                changed = EnvironmentNameSize(changes[c]) == size && strncmp(environ[i], changes[c], size) == 0;
            if (!changed)
                list[at++] = environ[i];
        }
        for (u32 c = 0; c < count; c++)
        {
            if (changes[c][EnvironmentNameSize(changes[c])] == '=')
                list[at++] = (c8*)changes[c];
        }
        list[at] = nullptr;
        return list;
    }

    b8 ProcessStart(Process* process, const c8* const* arguments, u32 argumentCount, const c8* directory, b8 inputPiped, const c8* const* environment, u32 environmentCount)
    {
        *process = {};

        if (argumentCount == 0)
            return TOOL_FAIL("No program to start");

        c8** variables = nullptr;
        if (environment != nullptr)
        {
            variables = EnvironmentMake(environment, environmentCount);
            if (variables == nullptr)
                return TOOL_FAIL("Out of memory for an environment");
        }
        TOOL_DEFER(free(variables));

        c8** list = (c8**)malloc(((u64)argumentCount + 1) * sizeof(c8*));
        if (list == nullptr)
            return TOOL_FAIL("Out of memory for an argument list");

        for (u32 i = 0; i < argumentCount; i++)
            list[i] = (c8*)arguments[i];
        list[argumentCount] = nullptr;

        // The second pipe tells why the program couldn't start: it closes unused once exec succeeds
        i32 output[2];
        i32 status[2];
        if (pipe(output) != 0)
        {
            free(list);
            return TOOL_FAIL("Could not create a pipe: %s", strerror(errno));
        }
        if (pipe(status) != 0)
        {
            close(output[0]);
            close(output[1]);
            free(list);
            return TOOL_FAIL("Could not create a pipe: %s", strerror(errno));
        }
        fcntl(output[0], F_SETFD, FD_CLOEXEC);
        fcntl(status[0], F_SETFD, FD_CLOEXEC);
        fcntl(status[1], F_SETFD, FD_CLOEXEC);

        // Its input, where piped: only this program holds the write end, so the program sees its end once closed here
        i32 feed[2] = { -1, -1 };
        if (inputPiped)
        {
            if (pipe(feed) != 0)
            {
                i32 error = errno;
                close(output[0]);
                close(output[1]);
                close(status[0]);
                close(status[1]);
                free(list);
                return TOOL_FAIL("Could not create a pipe: %s", strerror(error));
            }
            fcntl(feed[1], F_SETFD, FD_CLOEXEC);
#if TOOL_APPLE
            fcntl(feed[1], F_SETNOSIGPIPE, 1);
#endif
        }

        pid_t child = fork();
        if (child < 0)
        {
            i32 error = errno;
            close(output[0]);
            close(output[1]);
            close(status[0]);
            close(status[1]);
            if (inputPiped)
            {
                close(feed[0]);
                close(feed[1]);
            }
            free(list);
            return TOOL_FAIL("Could not start %.64s: %s", arguments[0], strerror(error));
        }

        if (child == 0)
        {
            // A group of its own, led by it, which what it starts joins. The parent sets it too, so it holds from
            // whichever runs first
            setpgid(0, 0);
            i32 input = inputPiped ? feed[0] : open("/dev/null", O_RDONLY);
            dup2(input, 0);
            close(input);
            dup2(output[1], 1);
            dup2(output[1], 2);
            close(output[1]);

            if (variables != nullptr)
                environ = variables;
            if (directory == nullptr || chdir(directory) == 0)
                execvp(list[0], list);

            i32 error = errno;
            ssize_t written = write(status[1], &error, sizeof(error));
            (void)written;
            _exit(127);
        }

        setpgid(child, child);
        close(output[1]);
        close(status[1]);
        if (inputPiped)
            close(feed[0]);
        free(list);

        i32 error = 0;
        ssize_t got = read(status[0], &error, sizeof(error));
        close(status[0]);

        if (got == (ssize_t)sizeof(error))
        {
            close(output[0]);
            if (inputPiped)
                close(feed[1]);
            waitpid(child, nullptr, 0);
            return TOOL_FAIL("Could not start %.64s: %s", arguments[0], strerror(error));
        }

        process->handle = (u64)child;
        process->output = (u64)output[0] + DescriptorOffset;
        process->input = inputPiped ? (u64)feed[1] + DescriptorOffset : 0;
        return true;
    }

    b8 ProcessWrite(Process* process, const void* source, u64 size)
    {
        if (process->input == 0)
            return TOOL_FAIL("The program's input isn't piped, or was closed");

        // A write to a program that stopped reading raises SIGPIPE, which would end this program: held back on this thread
        // and taken if raised, so only the write fails. Apple's pipe is told not to raise it at all.
#if !TOOL_APPLE
        sigset_t pipeSignal;
        sigset_t before;
        sigemptyset(&pipeSignal);
        sigaddset(&pipeSignal, SIGPIPE);
        sigset_t pending;
        sigpending(&pending);
        b8 pendingBefore = sigismember(&pending, SIGPIPE) == 1;
        pthread_sigmask(SIG_BLOCK, &pipeSignal, &before);
#endif

        const u8* at = (const u8*)source;
        i32 error = 0;
        while (size > 0)
        {
            ssize_t written = write((i32)(process->input - DescriptorOffset), at, size);
            if (written < 0)
            {
                if (errno == EINTR)
                    continue;
                error = errno;
                break;
            }
            at += written;
            size -= (u64)written;
        }

#if !TOOL_APPLE
        if (error == EPIPE && !pendingBefore)
        {
            timespec none = {};
            sigtimedwait(&pipeSignal, nullptr, &none);
        }
        pthread_sigmask(SIG_SETMASK, &before, nullptr);
#endif

        if (error == EPIPE)
            return TOOL_FAIL("The program stopped reading its input");
        if (error != 0)
            return TOOL_FAIL("Could not write to a process: %s", strerror(error));
        return true;
    }

    void ProcessInputClose(Process* process)
    {
        if (process->input != 0)
            close((i32)(process->input - DescriptorOffset));
        process->input = 0;
    }

    b8 ProcessRead(Process* process, void* destination, u64 capacity, u64* outRead)
    {
        *outRead = 0;

        for (;;)
        {
            ssize_t got = read((i32)(process->output - DescriptorOffset), destination, capacity);
            if (got >= 0)
            {
                *outRead = (u64)got;
                return true;
            }

            if (errno != EINTR)
                return TOOL_FAIL("Could not read from a process: %s", strerror(errno));
        }
    }

    b8 ProcessWait(Process* process, i32* outExitCode)
    {
        i32 status = 0;
        for (;;)
        {
            if (waitpid((pid_t)process->handle, &status, 0) >= 0)
                break;

            if (errno != EINTR)
                return TOOL_FAIL("Could not wait for a process: %s", strerror(errno));
        }

        *outExitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        process->handle = 0;
        return true;
    }

    void ProcessKill(Process* process)
    {
        // The group, or the program alone where its group is gone
        if (process->handle != 0 && kill(-(pid_t)process->handle, SIGKILL) != 0)
            kill((pid_t)process->handle, SIGKILL);
    }

    void ProcessClose(Process* process)
    {
        ProcessInputClose(process);
        if (process->output != 0)
            close((i32)(process->output - DescriptorOffset));

        *process = {};
    }

    // Whether the file at 'path' is named 'name'
    static b8 ProcessPathNamed(const c8* path, const c8* name)
    {
        const c8* slash = strrchr(path, '/');
        return strcmp(slash != nullptr ? slash + 1 : path, name) == 0;
    }

    u32 ProcessCurrentId()
    {
        return (u32)getpid();
    }

    b8 ProcessRunning(const c8* name)
    {
#if TOOL_APPLE
        i32 most = proc_listallpids(nullptr, 0);
        if (most <= 0)
            return false;
        most += 64; // Room for those started since
        pid_t* pids = (pid_t*)malloc((u64)most * sizeof(pid_t));
        if (pids == nullptr)
            return false;
        i32 count = proc_listallpids(pids, most * (i32)sizeof(pid_t));
        b8 found = false;
        for (i32 i = 0; i < count && !found; i++)
        {
            c8 path[PROC_PIDPATHINFO_MAXSIZE];
            if (proc_pidpath(pids[i], path, sizeof(path)) > 0)
                found = ProcessPathNamed(path, name);
        }
        free(pids);
        return found;
#else
        // Each program's /proc/<pid>/exe links to its file, readable for this user's own
        DIR* directory = opendir("/proc");
        if (directory == nullptr)
            return false;
        b8 found = false;
        for (dirent* entry = readdir(directory); entry != nullptr && !found; entry = readdir(directory))
        {
            if (entry->d_name[0] < '1' || entry->d_name[0] > '9')
                continue;
            c8 link[sizeof(entry->d_name) + 16];
            snprintf(link, sizeof(link), "/proc/%s/exe", entry->d_name);
            c8 path[4096];
            ssize_t size = readlink(link, path, sizeof(path) - 1);
            if (size <= 0)
                continue;
            path[size] = '\0';
            found = ProcessPathNamed(path, name);
        }
        closedir(directory);
        return found;
#endif
    }

#else

    //- No processes

    b8 ProcessStart(Process* process, const c8* const* arguments, u32 argumentCount, const c8* directory, b8 inputPiped, const c8* const* environment, u32 environmentCount)
    {
        *process = {};
        return TOOL_FAIL("Programs can't be started here");
    }

    b8 ProcessRead(Process* process, void* destination, u64 capacity, u64* outRead)
    {
        *outRead = 0;
        return true;
    }

    b8 ProcessWrite(Process* process, const void* source, u64 size)
    {
        return TOOL_FAIL("Programs can't be started here");
    }

    void ProcessInputClose(Process* process)
    {
    }

    b8 ProcessWait(Process* process, i32* outExitCode)
    {
        return TOOL_FAIL("Programs can't be started here");
    }

    void ProcessKill(Process* process)
    {
    }

    void ProcessClose(Process* process)
    {
        *process = {};
    }

    u32 ProcessCurrentId()
    {
        return 0;
    }

    b8 ProcessRunning(const c8* name)
    {
        return false;
    }

#endif

    //- To its end

    b8 ProcessRun(const c8* const* arguments, u32 argumentCount, const c8* directory, c8* output, u64 capacity, u64* outSize, i32* outExitCode, ProcessStop* stop)
    {
        TOOL_ASSERT(capacity > 0, "Room for at least the terminator");
        output[0] = 0;
        *outSize = 0;
        *outExitCode = -1;

        // Started under the stop's lock, so a stop either comes first or finds it running
        Process process = {};
        if (stop != nullptr)
        {
            MutexLock(&stop->mutex);
            if (stop->stopped)
            {
                MutexUnlock(&stop->mutex);
                return TOOL_FAIL("Stopped before %.64s started", argumentCount > 0 ? arguments[0] : "it");
            }
        }
        b8 started = ProcessStart(&process, arguments, argumentCount, directory);
        if (stop != nullptr)
        {
            stop->running = process;
            stop->live = started;
            MutexUnlock(&stop->mutex);
        }
        if (!started)
            return false;

        // Read to its end, whatever fits being kept
        u64 used = 0;
        b8 read = true;
        for (;;)
        {
            c8 dropped[1024];
            b8 room = used + 1 < capacity;
            u64 got = 0;
            if (!ProcessRead(&process, room ? output + used : dropped, room ? capacity - 1 - used : sizeof(dropped), &got))
            {
                read = false;
                break;
            }
            if (got == 0)
                break;
            if (room)
                used += got;
        }
        output[used] = 0;
        *outSize = used;

        // Still stoppable while waited for, as a program may close its output and go on. The stop kills through its own
        // copy, which the wait leaves alone.
        if (!read)
            ProcessKill(&process);
        b8 waited = ProcessWait(&process, outExitCode);
        b8 stopped = false;
        if (stop != nullptr)
        {
            MutexLock(&stop->mutex);
            stop->live = false;
            stopped = stop->stopped;
            MutexUnlock(&stop->mutex);
        }
        ProcessClose(&process);
        if (stopped)
            return TOOL_FAIL("Stopped %.64s", arguments[0]);
        return read && waited;
    }

    void ProcessStopNow(ProcessStop* stop)
    {
        MutexLock(&stop->mutex);
        stop->stopped = true;
        if (stop->live)
            ProcessKill(&stop->running);
        MutexUnlock(&stop->mutex);
    }

    b8 ProcessStopped(ProcessStop* stop)
    {
        MutexLock(&stop->mutex);
        b8 stopped = stop->stopped;
        MutexUnlock(&stop->mutex);
        return stopped;
    }
}
