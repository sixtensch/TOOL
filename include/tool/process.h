#ifndef _TOOL_PROCESS_H
#define _TOOL_PROCESS_H

#include "basics.h"
#include "threading.h"



//~ Processes
//
// Starts another program, reads what it prints, and waits for it to end. Its standard output and error come merged
// through one stream. Its standard input is empty, or, started with its input piped, what is written to it until that
// is closed, as an encoder takes frames. Text is UTF-8. Arguments go to the program exactly as given,
// so nothing needs quoting for a shell, and no shell is involved. Functions that can fail return false and record why
// in the thread's error record (error.h). Programs can't be started on the web, where ProcessStart always fails.
//
// A program and whatever it starts are held together, in a job object on Windows and a process group of their own on
// Unix, so ending it ends them all. On Unix the group is in the terminal's background: its Ctrl+C doesn't reach them,
// and one reading from the terminal stops.
//
// Process process = {};
// const c8* arguments[] = { "tool.exe", "--name", "a value" };
// if (ProcessStart(&process, arguments, 3))
// {
//     u64 read;
//     while (ProcessRead(&process, buffer, sizeof(buffer), &read) && read > 0)
//         ...
//
//     i32 code;
//     ProcessWait(&process, &code);
//     ProcessClose(&process);
// }
//
// Or all at once, which another thread may stop midway:
//
// ProcessStop stop = {};
// c8 output[4096];
// u64 size;
// i32 code;
// if (ProcessRun(arguments, 3, nullptr, output, sizeof(output), &size, &code, &stop))
//     ...
// ProcessStopNow(&stop); // From another thread
//
// A program reading its input prints as it goes, so one thread writes while another reads: each waits on a full pipe,
// and killing it from a third ends both waits.



namespace Tool
{
    //- Types

    // A started program. Zeroed is none.
    struct Process
    {
        u64 handle; // Internal
        u64 output; // Internal
        u64 input;  // Internal: the pipe to its standard input, 0 where it reads nothing
        u64 group;  // Internal: Windows' job holding it and what it starts, 0 where none could be made
    };

    // Lets another thread stop a ProcessRun midway. Zeroed is ready; once stopped, it stops every run given it.
    struct ProcessStop
    {
        Mutex mutex;     // Internal
        Process running; // Internal: the run's program, until it has been waited for
        b8 live;         // Internal: 'running' is
        b8 stopped;      // Internal: read it through ProcessStopped
    };



    //- Functions

    //~ Step by step

    // Start a program: arguments[0] is its path, or a name found through the system's search path. It runs in
    // 'directory', or in this program's working directory for null. 'inputPiped' gives it a standard input written by
    // ProcessWrite. It gets this program's environment with 'environment's changes made, each "NAME=value" setting a
    // variable and a bare "NAME" dropping it, names ignoring case on Windows as Windows does; null changes nothing. False
    // if it could not be started.
    b8 ProcessStart(Process* process, const c8* const* arguments, u32 argumentCount, const c8* directory = nullptr, b8 inputPiped = false, const c8* const* environment = nullptr, u32 environmentCount = 0);

    // Read what the program has printed, waiting for some if there is none yet. 'outRead' is 0 once it has ended and
    // everything was read. A program printing more than is read waits for it, so read until then before waiting.
    b8 ProcessRead(Process* process, void* destination, u64 capacity, u64* outRead);

    // Write all of 'size' bytes to the input of a program started with it piped, waiting while it is behind. False if it
    // ended, closed its input or was killed first, or the write failed. One thread at a time, while another reads.
    b8 ProcessWrite(Process* process, const void* source, u64 size);

    // End the program's input, as the end of a file, which a program reading to the end waits for. Nothing where it
    // isn't piped or is already closed.
    void ProcessInputClose(Process* process);

    // Wait for the program to end, and report its exit code.
    b8 ProcessWait(Process* process, i32* outExitCode);

    // End the program and everything it started, now, without their cooperation. It still has to be waited for or
    // closed. Any thread, while another reads or waits.
    void ProcessKill(Process* process);

    // Release the process, closing its input. The program, and what it started, go on running if they haven't ended.
    void ProcessClose(Process* process);

    //~ To its end

    // Start a program, as ProcessStart, and read it to its end: what it prints is kept in 'output' as far as
    // 'capacity' holds, terminated, and the rest read and dropped, so it never waits on a full pipe. Then wait for it.
    // 'outSize' is what was kept, without the terminator. False if it couldn't be started or waited for, or was
    // stopped, whatever it printed until then kept. 'stop' may be null.
    b8 ProcessRun(const c8* const* arguments, u32 argumentCount, const c8* directory, c8* output, u64 capacity, u64* outSize, i32* outExitCode, ProcessStop* stop = nullptr);

    // End the run given 'stop' and everything its program started, or the next one, before it starts. Any thread.
    void ProcessStopNow(ProcessStop* stop);

    b8 ProcessStopped(ProcessStop* stop); // Whether ProcessStopNow was called. Any thread

    //~ Others running

    // Whether a program whose file is named 'name', as "Code.exe", runs among those this one may see: compared ignoring
    // ASCII case on Windows and exactly elsewhere, where a program's file is the one its link resolves to. False where
    // none does, or they can't be listed, as on the web.
    b8 ProcessRunning(const c8* name);

    u32 ProcessCurrentId(); // This program's id, as the system numbers processes; 0 where there are none, as on the web
}

#endif //_TOOL_PROCESS_H
