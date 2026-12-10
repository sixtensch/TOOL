#include "tool.h"
#include "test.h"
#include <string.h>

using namespace Tool;



#if !TOOL_WEB

#if TOOL_WINDOWS
static const c8* shell = "cmd";
static const c8* shellRun = "/c";
#else
static const c8* shell = "sh";
static const c8* shellRun = "-c";
#endif

// Runs a shell line to its end, collecting everything it prints. Returns its exit code.
static i32 Run(const c8* line, c8* output, u64 capacity, const c8* directory = nullptr, const c8* const* environment = nullptr, u32 environmentCount = 0)
{
	const c8* arguments[] = { shell, shellRun, line };

	Process process = {};
	TOOL_ASSERT(ProcessStart(&process, arguments, 3, directory, false, environment, environmentCount));

	u64 used = 0;
	for (;;)
	{
		u64 read = 0;
		TOOL_ASSERT(ProcessRead(&process, output + used, capacity - 1 - used, &read));
		if (read == 0)
			break;
		used += read;
	}
	output[used] = 0;

	i32 code = -1;
	TOOL_ASSERT(ProcessWait(&process, &code));
	ProcessClose(&process);
	return code;
}

#endif

void TestProcess()
{
#if !TOOL_WEB
	c8 output[4096];

	// What it prints, on either stream, and its exit code
	TOOL_ASSERT(Run("echo one two", output, sizeof(output)) == 0);
	TOOL_ASSERT(strstr(output, "one two") != nullptr);

	TOOL_ASSERT(Run("echo problem 1>&2", output, sizeof(output)) == 0);
	TOOL_ASSERT(strstr(output, "problem") != nullptr);

	TOOL_ASSERT(Run("exit 3", output, sizeof(output)) == 3);

	// More than a pipe holds at once
#if TOOL_WINDOWS
	const c8* many = "for /L %i in (1,1,2000) do @echo line %i";
#else
	const c8* many = "i=0; while [ $i -lt 2000 ]; do echo line $i; i=$((i+1)); done";
#endif
	static c8 large[1024 * 1024];
	TOOL_ASSERT(Run(many, large, sizeof(large)) == 0);
	TOOL_ASSERT(strstr(large, "line 2000") != nullptr || strstr(large, "line 1999") != nullptr);

	// The folder it runs in
	const c8* folder = "tooltest_process_folder";
	TOOL_ASSERT(DirectoryCreate(folder));
#if TOOL_WINDOWS
	TOOL_ASSERT(Run("cd", output, sizeof(output), folder) == 0);
#else
	TOOL_ASSERT(Run("pwd", output, sizeof(output), folder) == 0);
#endif
	TOOL_ASSERT(strstr(output, folder) != nullptr);
	TOOL_ASSERT(DirectoryDelete(folder));

	// Its environment: a variable set reaches it, and one this program has, dropped, doesn't
#if TOOL_WINDOWS
	const c8* changes[] = { "TOOLTEST_SET=one", "os" }; // Windows' names ignore case
	TOOL_ASSERT(Run("echo [%TOOLTEST_SET%] [%OS%]", output, sizeof(output), nullptr, changes, 2) == 0);
	TOOL_ASSERT(strstr(output, "[one] [%OS%]") != nullptr);
	TOOL_ASSERT(Run("echo [%OS%]", output, sizeof(output)) == 0 && strstr(output, "[%OS%]") == nullptr);
#else
	const c8* changes[] = { "TOOLTEST_SET=one", "HOME" };
	TOOL_ASSERT(Run("echo \"[$TOOLTEST_SET] [${HOME-none}]\"", output, sizeof(output), nullptr, changes, 2) == 0);
	TOOL_ASSERT(strstr(output, "[one] [none]") != nullptr);
#endif

	// A program that isn't there fails to start, and leaves nothing behind
	const c8* missing[] = { "tooltest_no_such_program" };
	Process process = {};
	TOOL_ASSERT(!ProcessStart(&process, missing, 1));
	TOOL_ASSERT(process.handle == 0 && process.output == 0);

	// Ended from outside
#if TOOL_WINDOWS
	const c8* endless[] = { "cmd", "/c", "ping -n 60 127.0.0.1 > NUL" };
#else
	const c8* endless[] = { "sleep", "60" };
#endif
	TOOL_ASSERT(ProcessStart(&process, endless, sizeof(endless) / sizeof(endless[0])));
	ProcessKill(&process);
	i32 code = 0;
	TOOL_ASSERT(ProcessWait(&process, &code));
	TOOL_ASSERT(code != 0);
	ProcessClose(&process);

	// Killing ends what it started too, whose hold on the output would otherwise keep reading for a minute
#if TOOL_WINDOWS
	const c8* parent[] = { "cmd", "/c", "ping -n 60 127.0.0.1 > NUL" };
#else
	const c8* parent[] = { "sh", "-c", "sleep 60; echo late" };
#endif
	Timepoint killed = TimepointNow();
	TOOL_ASSERT(ProcessStart(&process, parent, 3));
	ThreadSleep(200);
	ProcessKill(&process);
	u64 read = 0;
	while (ProcessRead(&process, output, sizeof(output), &read) && read > 0) {}
	TOOL_ASSERT(ProcessWait(&process, &code));
	ProcessClose(&process);
	TOOL_ASSERT(SecondsSince<f64>(killed) < 20.0);

	// A piped input: what is written reaches it, and closing it ends what it reads
	const c8* sorting[] = { "sort" };
	TOOL_ASSERT(ProcessStart(&process, sorting, 1, nullptr, true));
	const c8 unsorted[] = "pear\napple\n";
	TOOL_ASSERT(ProcessWrite(&process, unsorted, sizeof(unsorted) - 1));
	ProcessInputClose(&process);
	u64 sortedSize = 0;
	while (ProcessRead(&process, output + sortedSize, sizeof(output) - 1 - sortedSize, &read) && read > 0)
		sortedSize += read;
	output[sortedSize] = 0;
	TOOL_ASSERT(ProcessWait(&process, &code) && code == 0);
	ProcessClose(&process);
	TOOL_ASSERT(strstr(output, "apple") != nullptr && strstr(output, "pear") > strstr(output, "apple"));

	// More than a pipe holds, read back on another thread as it is written
#if TOOL_WINDOWS
	const c8* passing[] = { "findstr", "^" };
#else
	const c8* passing[] = { "cat" };
#endif
	struct Passed
	{
		Process* process;
		u64 size;
	};
	TOOL_ASSERT(ProcessStart(&process, passing, sizeof(passing) / sizeof(passing[0]), nullptr, true));
	Passed passed = { &process, 0 };
	Thread reader = ThreadCreate([](void* data)
	{
		Passed* passed = (Passed*)data;
		c8 buffer[65536];
		u64 got = 0;
		while (ProcessRead(passed->process, buffer, sizeof(buffer), &got) && got > 0)
			passed->size += got;
	}, &passed);
	TOOL_ASSERT(reader != 0);
	static c8 block[64 * 1024];
	for (u32 i = 0; i < sizeof(block); i++)
		block[i] = (i % 64 == 63) ? '\n' : 'x';
	for (u32 i = 0; i < 64; i++)
		TOOL_ASSERT(ProcessWrite(&process, block, sizeof(block)));
	ProcessInputClose(&process);
	ThreadJoin(reader);
	TOOL_ASSERT(ProcessWait(&process, &code) && code == 0);
	ProcessClose(&process);
	TOOL_ASSERT(passed.size >= 64 * sizeof(block)); // Windows' findstr may end lines with \r\n

	// Writing to a program that has ended fails, and only the write
	const c8* quitting[] = { shell, shellRun, "exit 0" };
	TOOL_ASSERT(ProcessStart(&process, quitting, 3, nullptr, true));
	TOOL_ASSERT(ProcessWait(&process, &code) && code == 0);
	TOOL_ASSERT(!ProcessWrite(&process, block, sizeof(block)));
	ProcessClose(&process);

	// Not piped, it can't be written to
	TOOL_ASSERT(ProcessStart(&process, quitting, 3));
	TOOL_ASSERT(!ProcessWrite(&process, block, sizeof(block)));
	TOOL_ASSERT(ProcessWait(&process, &code));
	ProcessClose(&process);

	// Run to its end: what it said, kept as far as it fits
	u64 size = 0;
	const c8* hello[] = { shell, shellRun, "echo hello" };
	TOOL_ASSERT(ProcessRun(hello, 3, nullptr, output, sizeof(output), &size, &code));
	TOOL_ASSERT(code == 0 && strstr(output, "hello") != nullptr && size == strlen(output));

	const c8* lines[] = { shell, shellRun, many };
	c8 small[8];
	TOOL_ASSERT(ProcessRun(lines, 3, nullptr, small, sizeof(small), &size, &code));
	TOOL_ASSERT(code == 0 && size == sizeof(small) - 1 && small[size] == 0);

	const c8* failing[] = { shell, shellRun, "exit 5" };
	TOOL_ASSERT(ProcessRun(failing, 3, nullptr, output, sizeof(output), &size, &code));
	TOOL_ASSERT(code == 5);

	TOOL_ASSERT(!ProcessRun(missing, 1, nullptr, output, sizeof(output), &size, &code));

	// Stopped before it starts, it never does
	ProcessStop stop = {};
	TOOL_ASSERT(!ProcessStopped(&stop));
	ProcessStopNow(&stop);
	TOOL_ASSERT(ProcessStopped(&stop));
	TOOL_ASSERT(!ProcessRun(hello, 3, nullptr, output, sizeof(output), &size, &code, &stop));
	TOOL_ASSERT(size == 0);

	// Stopped from another thread midway, with what it started
	stop = {};
	Timepoint stopping = TimepointNow();
	Thread stopper = ThreadCreate([](void* data)
	{
		ThreadSleep(300);
		ProcessStopNow((ProcessStop*)data);
	}, &stop);
	TOOL_ASSERT(stopper != 0);
	TOOL_ASSERT(!ProcessRun(parent, 3, nullptr, output, sizeof(output), &size, &code, &stop));
	ThreadJoin(stopper);
	TOOL_ASSERT(ProcessStopped(&stop));
	TOOL_ASSERT(SecondsSince<f64>(stopping) < 20.0);

	// Others running: one waiting on its input is found by its file's name, and a name nothing has isn't
	TOOL_ASSERT(ProcessStart(&process, sorting, 1, nullptr, true));
#if TOOL_WINDOWS
	TOOL_ASSERT(ProcessRunning("SORT.exe"));
#else
	TOOL_ASSERT(ProcessRunning("sort"));
#endif
	ProcessInputClose(&process);
	while (ProcessRead(&process, output, sizeof(output), &read) && read > 0) {}
	TOOL_ASSERT(ProcessWait(&process, &code));
	ProcessClose(&process);
	TOOL_ASSERT(!ProcessRunning("tool-nothing-is-named-this"));

	// This program's own id, the same each time
	TOOL_ASSERT(ProcessCurrentId() != 0 && ProcessCurrentId() == ProcessCurrentId());
#endif

	printf("Process: passed\n");
}
