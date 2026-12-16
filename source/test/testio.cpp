#include "tool.h"
#include "test.h"
#include <stdio.h>
#include <string.h>

#if TOOL_UNIX
#include <unistd.h>
#endif

using namespace Tool;



static const c8* root = "tooltest_io";

static u8 Pattern(u64 i)
{
	return (u8)(i * 131 + (i >> 9));
}

// Whether 'directory' holds a whole-file write's temporary: a name ending in ".tmp" but 'kept', one the test made
static b8 TemporaryLeft(const c8* directory, const c8* kept = "")
{
	DirectoryIterator iterator;
	TOOL_ASSERT(DirectoryOpen(&iterator, directory));
	b8 left = false;
	while (DirectoryNext(&iterator))
	{
		u64 length = strlen(iterator.name);
		left = left || (length > 4 && strcmp(iterator.name + length - 4, ".tmp") == 0 && strcmp(iterator.name, kept) != 0);
	}
	DirectoryClose(&iterator);
	return left;
}

// Whether the file at 'path' holds exactly 'size' bytes of 'data'
static b8 Holds(const c8* path, const void* data, u64 size)
{
	void* read = nullptr;
	u64 readSize = 0;
	if (!FileReadAll(path, &read, &readSize, Allocator()))
		return false;
	b8 same = readSize == size && memcmp(read, data, size) == 0;
	AllocatorDealloc(Allocator(), read);
	return same;
}

static b8 Holds(const c8* path, const c8* text)
{
	return Holds(path, text, strlen(text));
}

static void TestFiles()
{
	const c8* path = "tooltest_io/a/file.bin";
	constexpr u64 size = 3 * 1024 * 1024 + 17;
	u8* data = (u8*)AllocatorAlloc(Allocator(), size);
	for (u64 i = 0; i < size; i++)
		data[i] = Pattern(i);

	// Write it, and fail to create it again.
	File file = 0;
	TOOL_ASSERT(FileOpen(&file, path, OpenModeNew));
	TOOL_ASSERT(FileWrite(file, data, size) && FilePosition(file) == size && FileSize(file) == size);
	TOOL_ASSERT(FileFlush(file));
	FileClose(file);
	TOOL_ASSERT(!FileOpen(&file, path, OpenModeNew) && file == 0);

	// Read it back in pieces, past the end, and from a seek.
	u8* back = (u8*)AllocatorAlloc(Allocator(), size);
	TOOL_ASSERT(FileOpen(&file, path, OpenModeRead));
	u64 read = 0;
	TOOL_ASSERT(FileRead(file, back, 1000, &read) && read == 1000);
	TOOL_ASSERT(FileRead(file, back + 1000, size, &read) && read == size - 1000);
	TOOL_ASSERT(memcmp(back, data, size) == 0);
	TOOL_ASSERT(FileRead(file, back, 16, &read) && read == 0);
	TOOL_ASSERT(FileSeek(file, 123457) && FilePosition(file) == 123457);
	u8 four[4] = {};
	TOOL_ASSERT(FileRead(file, four, 4, &read) && read == 4 && four[0] == Pattern(123457) && four[3] == Pattern(123460));

	// Read-only files refuse writes.
	TOOL_ASSERT(!FileWrite(file, data, 4));
	FileClose(file);

	// Editing keeps the contents around the change.
	TOOL_ASSERT(FileOpen(&file, path, OpenModeEditExisting));
	TOOL_ASSERT(FilePosition(file) == 0 && FileSeek(file, 10) && FileWrite(file, "edit", 4));
	FileClose(file);
	TOOL_ASSERT(FileOpen(&file, path, OpenModeRead) && FileSize(file) == size);
	TOOL_ASSERT(FileRead(file, back, 20, &read) && memcmp(back + 10, "edit", 4) == 0 && back[9] == Pattern(9) && back[14] == Pattern(14));
	FileClose(file);

	// Appending starts at the end, and overwriting empties.
	TOOL_ASSERT(FileOpen(&file, path, OpenModeAppendExisting) && FilePosition(file) == size);
	TOOL_ASSERT(FileWrite(file, "tail", 4) && FileSize(file) == size + 4);
	FileClose(file);
	TOOL_ASSERT(FileOpen(&file, path, OpenModeOverwriteExisting) && FileSize(file) == 0);
	FileClose(file);
	TOOL_ASSERT(FileOpen(&file, "tooltest_io/a/appended.txt", OpenModeNewOrAppend) && FileWrite(file, "one", 3));
	FileClose(file);
	TOOL_ASSERT(FileOpen(&file, "tooltest_io/a/appended.txt", OpenModeNewOrAppend) && FilePosition(file) == 3 && FileWrite(file, "two", 3));
	FileClose(file);

	// Existing-only modes need the file, and directories aren't files.
	TOOL_ASSERT(!FileOpen(&file, "tooltest_io/a/missing", OpenModeEditExisting));
	TOOL_ASSERT(!FileOpen(&file, "tooltest_io/a/missing", OpenModeRead));
	TOOL_ASSERT(!FileOpen(&file, "tooltest_io/a", OpenModeRead));

	// Whole files: a zero after the contents, and replacing leaves no temporary file behind.
	void* all = nullptr;
	u64 allSize = 0;
	TOOL_ASSERT(FileReadAll("tooltest_io/a/appended.txt", &all, &allSize, Allocator()));
	TOOL_ASSERT(allSize == 6 && memcmp(all, "onetwo", 7) == 0);
	AllocatorDealloc(Allocator(), all);

	TOOL_ASSERT(FileWriteAll("tooltest_io/a/whole.bin", data, size));
	TOOL_ASSERT(FileWriteAll("tooltest_io/a/whole.bin", "replaced", 8));
	TOOL_ASSERT(Holds("tooltest_io/a/whole.bin", "replaced"));
	TOOL_ASSERT(!TemporaryLeft("tooltest_io/a"));
	TOOL_ASSERT(!FileReadAll("tooltest_io/a/missing", &all, &allSize, Allocator()) && all == nullptr);

	// Not durable, the same once read back, replacing as one step all the same
	TOOL_ASSERT(FileWriteAll("tooltest_io/a/quick.bin", "quick", 5, fileRetryTimeout, false));
	TOOL_ASSERT(Holds("tooltest_io/a/quick.bin", "quick"));
	TOOL_ASSERT(!TemporaryLeft("tooltest_io/a"));

	// Written only where it differs: the same bytes leave the file and its time of change alone, past one chunk too
	const u64 longSize = 40 * 1024;
	u8* longData = (u8*)AllocatorAlloc(Allocator(), longSize);
	for (u64 i = 0; i < longSize; i++)
		longData[i] = (u8)(i * 7);
	TOOL_ASSERT(FileWriteAllIfDifferent("tooltest_io/a/same.bin", longData, longSize));
	PathInfo written = {};
	TOOL_ASSERT(PathInfoGet("tooltest_io/a/same.bin", &written) && written.size == longSize);
	ThreadSleep(50);
	TOOL_ASSERT(FileWriteAllIfDifferent("tooltest_io/a/same.bin", longData, longSize));
	PathInfo kept = {};
	TOOL_ASSERT(PathInfoGet("tooltest_io/a/same.bin", &kept) && kept.modified == written.modified);
	longData[longSize - 1]++;
	TOOL_ASSERT(FileWriteAllIfDifferent("tooltest_io/a/same.bin", longData, longSize));
	TOOL_ASSERT(Holds("tooltest_io/a/same.bin", longData, longSize));
	TOOL_ASSERT(FileWriteAllIfDifferent("tooltest_io/a/same.bin", "short", 5));
	TOOL_ASSERT(Holds("tooltest_io/a/same.bin", "short"));

	// Copied whole over what is there, past one piece and on a piece's edge, leaving no temporary file behind
	const u64 pieceSize = 32 * 1024;
	for (u32 i = 0; i < 3; i++)
	{
		u64 copied = i == 0 ? longSize : i == 1 ? pieceSize : 2 * pieceSize + 1;
		u8* pieces = (u8*)AllocatorAlloc(Allocator(), copied);
		for (u64 j = 0; j < copied; j++)
			pieces[j] = Pattern(j + i);
		TOOL_ASSERT(FileWriteAll("tooltest_io/a/original.bin", pieces, copied));
		TOOL_ASSERT(FileCopy("tooltest_io/a/original.bin", "tooltest_io/a/copy.bin"));
		TOOL_ASSERT(Holds("tooltest_io/a/copy.bin", pieces, copied));
		AllocatorDealloc(Allocator(), pieces);
	}
	TOOL_ASSERT(!TemporaryLeft("tooltest_io/a"));

	// A copy already the same is left alone, its time of change too, and one differing in its last byte isn't
	TOOL_ASSERT(FileWriteAll("tooltest_io/a/original.bin", longData, longSize));
	TOOL_ASSERT(FileCopy("tooltest_io/a/original.bin", "tooltest_io/a/copy.bin"));
	TOOL_ASSERT(PathInfoGet("tooltest_io/a/copy.bin", &written));
	ThreadSleep(50);
	TOOL_ASSERT(FileCopy("tooltest_io/a/original.bin", "tooltest_io/a/copy.bin"));
	TOOL_ASSERT(PathInfoGet("tooltest_io/a/copy.bin", &kept) && kept.modified == written.modified);
	longData[longSize - 1]++;
	TOOL_ASSERT(FileWriteAll("tooltest_io/a/original.bin", longData, longSize));
	TOOL_ASSERT(FileCopy("tooltest_io/a/original.bin", "tooltest_io/a/copy.bin"));
	TOOL_ASSERT(Holds("tooltest_io/a/copy.bin", longData, longSize));

	// An empty file copies, and a missing source or directory fails, leaving 'to' as it was
	TOOL_ASSERT(FileWriteAll("tooltest_io/a/empty.bin", "", 0));
	TOOL_ASSERT(FileCopy("tooltest_io/a/empty.bin", "tooltest_io/a/copy.bin"));
	TOOL_ASSERT(PathInfoGet("tooltest_io/a/copy.bin", &kept) && kept.size == 0);
	TOOL_ASSERT(!FileCopy("tooltest_io/a/missing", "tooltest_io/a/copy.bin"));
	TOOL_ASSERT(!FileCopy("tooltest_io/a/empty.bin", "tooltest_io/a/missing/copy.bin"));
	TOOL_ASSERT(FileExists("tooltest_io/a/copy.bin") && !DirectoryExists("tooltest_io/a/missing") && !TemporaryLeft("tooltest_io/a"));
	AllocatorDealloc(Allocator(), longData);

	AllocatorDealloc(Allocator(), data);
	AllocatorDealloc(Allocator(), back);
}

// Each whole-file write has a temporary of its own, so no file is ever written over but its target: a folder holding
// both 'x' and 'x.tmp' copies whole, in either order.
static void TestTemporaries()
{
	TOOL_ASSERT(DirectoryCreate("tooltest_io/pair/from"));
	TOOL_ASSERT(FileWriteAll("tooltest_io/pair/from/x.tmp", "named as a temporary", 20));
	TOOL_ASSERT(FileWriteAll("tooltest_io/pair/from/x", "first", 5));
	TOOL_ASSERT(FileWriteAll("tooltest_io/pair/from/x", "second", 6));
	TOOL_ASSERT(Holds("tooltest_io/pair/from/x", "second") && Holds("tooltest_io/pair/from/x.tmp", "named as a temporary"));

	for (u32 order = 0; order < 2; order++)
	{
		TOOL_ASSERT(DirectoryDeleteTree("tooltest_io/pair/to") && DirectoryCreate("tooltest_io/pair/to"));
		const c8* names[2] = { order == 0 ? "x.tmp" : "x", order == 0 ? "x" : "x.tmp" };
		for (const c8* name : names)
		{
			c8 from[64];
			c8 to[64];
			snprintf(from, sizeof(from), "tooltest_io/pair/from/%s", name);
			snprintf(to, sizeof(to), "tooltest_io/pair/to/%s", name);
			TOOL_ASSERT(FileCopy(from, to), "%s", ErrorMessage());
		}
		TOOL_ASSERT(Holds("tooltest_io/pair/to/x", "second") && Holds("tooltest_io/pair/to/x.tmp", "named as a temporary"));
		TOOL_ASSERT(!TemporaryLeft("tooltest_io/pair/to", "x.tmp"));
	}

	// A copy replacing what differs leaves its neighbour alone too
	TOOL_ASSERT(FileWriteAll("tooltest_io/pair/to/x", "stale", 5));
	TOOL_ASSERT(FileCopy("tooltest_io/pair/from/x", "tooltest_io/pair/to/x"));
	TOOL_ASSERT(Holds("tooltest_io/pair/to/x", "second") && Holds("tooltest_io/pair/to/x.tmp", "named as a temporary"));

	// Writes in a row each take a name afresh, and leave none behind
	for (u32 i = 0; i < 64; i++)
	{
		c8 text[16];
		snprintf(text, sizeof(text), "write %u", i);
		TOOL_ASSERT(FileWriteAll("tooltest_io/pair/to/x", text, strlen(text)));
		TOOL_ASSERT(Holds("tooltest_io/pair/to/x", text));
	}
	TOOL_ASSERT(!TemporaryLeft("tooltest_io/pair/to", "x.tmp") && Holds("tooltest_io/pair/to/x.tmp", "named as a temporary"));
}

// Whether 'text' made a name, into a buffer of 'capacity' bytes, is 'expected'
static b8 NameMade(const c8* text, const c8* expected, u32 capacity = 256)
{
	c8 name[256];
	PathNameMake(text, name, capacity);
	return strcmp(name, expected) == 0;
}

// Any text made a name a file can take on every system
static void TestNames()
{
	// What no system lets a name hold goes, and so do the dots and spaces it would end with
	TOOL_ASSERT(NameMade("Willow: Shooter", "Willow Shooter"));
	TOOL_ASSERT(NameMade("a/b\\c:d*e?f\"g<h>i|j", "abcdefghij"));
	TOOL_ASSERT(NameMade("\x01tab\there\x7F", "tabhere\x7F"));
	TOOL_ASSERT(NameMade("name. . .", "name") && NameMade(".hidden", ".hidden") && NameMade("  lead", "  lead"));
	TOOL_ASSERT(NameMade("...", "") && NameMade("", "") && NameMade(":?*", ""));
	TOOL_ASSERT(NameMade("\xC3\xBC" "ber \xE2\x9C\x93", "\xC3\xBC" "ber \xE2\x9C\x93"));

	// Windows' device names, in any case and with or without an extension, take a '_'; longer names are names
	TOOL_ASSERT(NameMade("con", "con_") && NameMade("NUL.txt", "NUL_.txt") && NameMade("Aux.tar.gz", "Aux_.tar.gz"));
	TOOL_ASSERT(NameMade("CON .txt", "CON_ .txt") && NameMade("prn.", "prn_"));
	TOOL_ASSERT(NameMade("COM1", "COM1_") && NameMade("lpt9.log", "lpt9_.log") && NameMade("COM0", "COM0_"));
	TOOL_ASSERT(NameMade("LPT\xC2\xB9", "LPT\xC2\xB9_") && NameMade("COM\xC2\xB3.x", "COM\xC2\xB3_.x"));
	TOOL_ASSERT(NameMade("console", "console") && NameMade("COM10", "COM10") && NameMade("COMA", "COMA") && NameMade("xCON", "xCON"));

	// At most 255 bytes, or what the buffer holds, cut between UTF-8 characters and before trailing dots
	c8 longText[400];
	c8 expected[256];
	memset(longText, 'a', 300);
	longText[300] = 0;
	memset(expected, 'a', 255);
	expected[255] = 0;
	TOOL_ASSERT(NameMade(longText, expected));
	memcpy(longText + 254, "\xC3\xBC", 3);
	expected[254] = 0;
	TOOL_ASSERT(NameMade(longText, expected));
	memcpy(longText + 253, "\xE2\x9C\x93", 4);
	expected[253] = 0;
	TOOL_ASSERT(NameMade(longText, expected));
	TOOL_ASSERT(NameMade("abcdef", "abc", 4) && NameMade("ab.cd", "ab", 4) && NameMade("a\xC3\xBC", "a", 3) && NameMade("x", "", 1));
	TOOL_ASSERT(NameMade("CON", "CO_", 4) && NameMade("CONSOLE", "CO_", 4) && NameMade("COM1", "CO_1", 5));

	// Each names a file that can be written and read back
	const c8* texts[] = { "Willow: Shooter?. ", "nul", "COM1.txt", "a|b" };
	const c8* names[] = { "Willow Shooter", "nul_", "COM1_.txt", "ab" };
	for (u32 i = 0; i < 4; i++)
	{
		c8 name[256];
		c8 path[300];
		PathNameMake(texts[i], name, sizeof(name));
		TOOL_ASSERT(strcmp(name, names[i]) == 0, "%s", name);
		snprintf(path, sizeof(path), "tooltest_io/%s", name);
		TOOL_ASSERT(FileWriteAll(path, "n", 1), "%s", ErrorMessage());
		TOOL_ASSERT(Holds(path, "n") && FileDelete(path));
	}

	// The longest, of one-byte characters and of three, are written and copied through temporaries cut to fit
	c8 longest[2][256];
	memset(longest[0], 'a', 255);
	longest[0][255] = 0;
	for (u32 i = 0; i < 85; i++)
		memcpy(longest[1] + 3 * i, "\xE2\x9C\x93", 3);
	longest[1][255] = 0;
	TOOL_ASSERT(DirectoryCreate("tooltest_io/longest"));
	for (u32 i = 0; i < 2; i++)
	{
		c8 name[256];
		PathNameMake(longest[i], name, sizeof(name));
		TOOL_ASSERT(strcmp(name, longest[i]) == 0);
		c8 path[300];
		c8 copy[300];
		snprintf(path, sizeof(path), "tooltest_io/longest/%s", name);
		snprintf(copy, sizeof(copy), "tooltest_io/longest/%s", longest[1 - i]);
		TOOL_ASSERT(FileWriteAll(path, "long", 4), "%s", ErrorMessage());
		TOOL_ASSERT(FileCopy(path, copy), "%s", ErrorMessage());
		TOOL_ASSERT(Holds(path, "long") && Holds(copy, "long") && !TemporaryLeft("tooltest_io/longest"));
		TOOL_ASSERT(FileDelete(path) && FileDelete(copy));
	}
}

static void TestPaths()
{
	// Info for files and directories, with times on the same clock as SystemTimepointNow.
	PathInfo info = {};
	TOOL_ASSERT(PathInfoGet("tooltest_io/a/whole.bin", &info) && !info.directory && info.size == 8);
	SystemTimepoint now = SystemTimepointNow(false);
	u64 minute = 60ull * 10000000;
	TOOL_ASSERT(info.modified + minute > now && info.modified < now + minute);
	TOOL_ASSERT(PathInfoGet("tooltest_io/a", &info) && info.directory && info.size == 0);
	TOOL_ASSERT(!PathInfoGet("tooltest_io/missing", &info));
	TOOL_ASSERT(FileExists("tooltest_io/a/whole.bin") && !DirectoryExists("tooltest_io/a/whole.bin"));
	TOOL_ASSERT(DirectoryExists("tooltest_io/a") && !FileExists("tooltest_io/a"));
	TOOL_ASSERT(DirectoryExists("tooltest_io/a/"));
#if TOOL_WINDOWS
	TOOL_ASSERT(DirectoryExists("tooltest_io\\a")); // Elsewhere '\' is part of a name
#endif

	// Moves rename, cross directories and replace.
	TOOL_ASSERT(FileMove("tooltest_io/a/appended.txt", "tooltest_io/a/b/moved.txt"));
	TOOL_ASSERT(!FileExists("tooltest_io/a/appended.txt") && FileExists("tooltest_io/a/b/moved.txt"));
	TOOL_ASSERT(FileMove("tooltest_io/a/b/moved.txt", "tooltest_io/a/whole.bin"));
	TOOL_ASSERT(PathInfoGet("tooltest_io/a/whole.bin", &info) && info.size == 6);
	TOOL_ASSERT(FileMove("tooltest_io/a/b/c", "tooltest_io/a/b/renamed") && DirectoryExists("tooltest_io/a/b/renamed"));

	// Deleting: files, and only empty directories.
	TOOL_ASSERT(!DirectoryDelete("tooltest_io/a"));
	TOOL_ASSERT(FileDelete("tooltest_io/a/file.bin") && !FileExists("tooltest_io/a/file.bin"));
	TOOL_ASSERT(!FileDelete("tooltest_io/a/file.bin"));
	TOOL_ASSERT(DirectoryDelete("tooltest_io/a/b/renamed") && !DirectoryExists("tooltest_io/a/b/renamed"));

	// UTF-8 names go in and come back out the same.
	const c8* unicode = "tooltest_io/\xC3\xBCn\xC3\xAF" "c\xC3\xB8" "d\xC3\xA9 \xE2\x9C\x93.txt"; // "unicode" with accents, and a check mark
	TOOL_ASSERT(FileWriteAll(unicode, "u", 1) && FileExists(unicode));

	// The executable's directory is a real directory, with '/' separators and no trailing one.
	c8 executable[4096];
	TOOL_ASSERT(PathExecutableDirectory(executable, sizeof(executable)));
	u64 length = strlen(executable);
	TOOL_ASSERT(length > 0 && DirectoryExists(executable) && strchr(executable, '\\') == nullptr);
	TOOL_ASSERT(length == 1 || executable[length - 1] != '/');
	TOOL_ASSERT(!PathExecutableDirectory(executable, 2));

	// The executable's own file is in that directory, where it has one.
	c8 program[4096];
#if TOOL_WEB
	TOOL_ASSERT(!PathExecutable(program, sizeof(program)));
#else
	TOOL_ASSERT(PathExecutable(program, sizeof(program)) && PathExecutableDirectory(executable, sizeof(executable)));
	length = strlen(executable);
	TOOL_ASSERT(FileExists(program) && strchr(program, '\\') == nullptr);
	TOOL_ASSERT(strncmp(program, executable, length) == 0 && (program[length] == '/' || length == 1));
	TOOL_ASSERT(!PathExecutable(program, 2));
#endif

	// The user's data directory is absolute, with '/' separators and no trailing one.
	c8 userData[4096];
	TOOL_ASSERT(PathUserData(userData, sizeof(userData)));
	u64 userLength = strlen(userData);
	TOOL_ASSERT(userLength > 1 && strchr(userData, '\\') == nullptr && userData[userLength - 1] != '/');
	TOOL_ASSERT(userData[0] == '/' || userData[1] == ':');
	TOOL_ASSERT(!PathUserData(userData, 2));
	ErrorClear();

	// Absolute paths come from the text alone: relative ones join the working directory, "." and ".." go, and so
	// does a trailing '/' but a root's.
	c8 here[4096];
	c8 absolute[4096];
	TOOL_ASSERT(PathAbsolute(".", here, sizeof(here)));
	TOOL_ASSERT(strchr(here, '\\') == nullptr && DirectoryExists(here));
	TOOL_ASSERT(PathAbsolute("tooltest_io/./a/../b/", absolute, sizeof(absolute)));
	u64 hereLength = strlen(here);
	TOOL_ASSERT(strncmp(absolute, here, hereLength) == 0 && strcmp(absolute + hereLength, here[hereLength - 1] == '/' ? "tooltest_io/b" : "/tooltest_io/b") == 0, "%s", absolute);
#if TOOL_WINDOWS
	TOOL_ASSERT(PathAbsolute("C:\\x\\y\\..\\z\\", absolute, sizeof(absolute)) && strcmp(absolute, "C:/x/z") == 0, "%s", absolute);
	TOOL_ASSERT(PathAbsolute("C:/x/..", absolute, sizeof(absolute)) && strcmp(absolute, "C:/") == 0, "%s", absolute);
#else
	TOOL_ASSERT(PathAbsolute("/x/y/../z/", absolute, sizeof(absolute)) && strcmp(absolute, "/x/z") == 0, "%s", absolute);
	TOOL_ASSERT(PathAbsolute("/x/../..", absolute, sizeof(absolute)) && strcmp(absolute, "/") == 0, "%s", absolute);
#endif
	TOOL_ASSERT(!PathAbsolute("tooltest_io", absolute, 2));
}

static void TestListing()
{
	// Exactly the entries, without '.' and '..', each with its info.
	TOOL_ASSERT(DirectoryCreate("tooltest_io/list/sub"));
	TOOL_ASSERT(FileWriteAll("tooltest_io/list/one.txt", "1", 1));
	TOOL_ASSERT(FileWriteAll("tooltest_io/list/two.txt", "22", 2));

	DirectoryIterator iterator;
	TOOL_ASSERT(DirectoryOpen(&iterator, "tooltest_io/list/"));
	u32 seen = 0;
	while (DirectoryNext(&iterator))
	{
		b8 one = strcmp(iterator.name, "one.txt") == 0;
		b8 two = strcmp(iterator.name, "two.txt") == 0;
		b8 sub = strcmp(iterator.name, "sub") == 0;
		TOOL_ASSERT(one || two || sub, "Unexpected entry %s", iterator.name);
		TOOL_ASSERT(iterator.info.directory == sub && iterator.info.size == (one ? 1u : two ? 2u : 0u));
		seen |= one ? 1 : two ? 2 : 4;
	}
	DirectoryClose(&iterator);
	DirectoryClose(&iterator);
	TOOL_ASSERT(seen == 7);

	TOOL_ASSERT(DirectoryOpen(&iterator, "tooltest_io/list/sub"));
	TOOL_ASSERT(!DirectoryNext(&iterator));
	DirectoryClose(&iterator);
	TOOL_ASSERT(!DirectoryOpen(&iterator, "tooltest_io/missing"));
	TOOL_ASSERT(!DirectoryOpen(&iterator, "tooltest_io/list/one.txt"));
}

// Makes 'link' point at the directory 'target': a junction on Windows, which needs no privilege, a symbolic link
// elsewhere.
static void LinkMake(const c8* link, const c8* target)
{
	c8 absolute[1024];
	TOOL_ASSERT(PathAbsolute(target, absolute, sizeof(absolute)));

#if TOOL_WINDOWS
	c8 name[1024];
	CStr8Copy(name, link, sizeof(name));
	for (c8* c = name; *c != 0; c++)
		if (*c == '/')
			*c = '\\';
	for (c8* c = absolute; *c != 0; c++)
		if (*c == '/')
			*c = '\\';

	const c8* arguments[] = { "cmd", "/c", "mklink", "/J", name, absolute };
	Process process = {};
	TOOL_ASSERT(ProcessStart(&process, arguments, 6));
	c8 output[512];
	u64 read = 0;
	while (ProcessRead(&process, output, sizeof(output), &read) && read > 0)
		;
	i32 code = -1;
	TOOL_ASSERT(ProcessWait(&process, &code) && code == 0, "mklink /J %s %s failed with %d", name, absolute, code);
	ProcessClose(&process);
#else
	TOOL_ASSERT(symlink(absolute, link) == 0);
#endif
}

static void TestDeleteTree()
{
	// Everything below goes, but a link goes alone: what it points at stays.
	TOOL_ASSERT(DirectoryCreate("tooltest_io/kept/inner"));
	TOOL_ASSERT(FileWriteAll("tooltest_io/kept/inner/file.txt", "kept", 4));
	TOOL_ASSERT(DirectoryCreate("tooltest_io/tree/a/b"));
	TOOL_ASSERT(FileWriteAll("tooltest_io/tree/a/b/file.txt", "gone", 4));
	TOOL_ASSERT(FileWriteAll("tooltest_io/tree/top.txt", "gone", 4));
	LinkMake("tooltest_io/tree/a/link", "tooltest_io/kept");

	PathInfo info = {};
	TOOL_ASSERT(PathInfoGet("tooltest_io/tree/a/link", &info) && info.link && info.directory);
	TOOL_ASSERT(PathInfoGet("tooltest_io/kept", &info) && !info.link && info.directory);

	DirectoryIterator iterator;
	TOOL_ASSERT(DirectoryOpen(&iterator, "tooltest_io/tree/a"));
	u32 seen = 0;
	while (DirectoryNext(&iterator))
	{
		b8 link = strcmp(iterator.name, "link") == 0;
		TOOL_ASSERT(iterator.info.link == link && iterator.info.directory);
		seen += link ? 1 : 0;
	}
	DirectoryClose(&iterator);
	TOOL_ASSERT(seen == 1);

	TOOL_ASSERT(DirectoryDeleteTree("tooltest_io/tree/"), "%s", ErrorMessage());
	TOOL_ASSERT(!PathInfoGet("tooltest_io/tree", &info));
	TOOL_ASSERT(FileExists("tooltest_io/kept/inner/file.txt"));

	// A link given itself goes alone too
	LinkMake("tooltest_io/alone", "tooltest_io/kept");
	TOOL_ASSERT(DirectoryDeleteTree("tooltest_io/alone"), "%s", ErrorMessage());
	TOOL_ASSERT(!PathInfoGet("tooltest_io/alone", &info));
	TOOL_ASSERT(FileExists("tooltest_io/kept/inner/file.txt"));

	// Nothing there is done already, and a file isn't a directory
	TOOL_ASSERT(DirectoryDeleteTree("tooltest_io/missing"));
	TOOL_ASSERT(!DirectoryDeleteTree("tooltest_io/kept/inner/file.txt"));
	TOOL_ASSERT(FileExists("tooltest_io/kept/inner/file.txt"));
}

// Past Windows' classic limit of 260 characters, relative and with '..' in it.
static void TestLongPaths()
{
	c8 path[1024];
	u64 length = CStr8Copy(path, "tooltest_io/long", sizeof(path));
	for (u32 i = 0; i < 6; i++)
		length += CStr8Copy(path + length, "/directory_with_a_name_long_enough_to_add_up_quickly_0123456789", sizeof(path) - length);
	TOOL_ASSERT(length > 300 && CStr8Size(path) == length);

	TOOL_ASSERT(DirectoryCreate(path) && DirectoryExists(path), "%s", ErrorMessage());
	c8 file[1100];
	snprintf(file, sizeof(file), "%s/../file_in_a_long_path.txt", path);
	TOOL_ASSERT(FileWriteAll(file, "deep", 4));

	TOOL_ASSERT(Holds(file, "deep"));

	PathInfo info = {};
	TOOL_ASSERT(PathInfoGet(file, &info) && info.size == 4);
}



// Takes changes until one of 'type' at 'path' comes, passing others by, as systems differ in what else they report.
static b8 WatchExpect(DirectoryWatch* watch, DirectoryChangeType type, const c8* path, b8 directory)
{
	Timepoint start = TimepointNow();
	DirectoryChange change;
	while (NanosecondsSince(start) < 3000000000ll)
		if (DirectoryWatchNext(watch, &change, 100) && change.type == type && strcmp(change.path, path) == 0)
			return change.directory == directory;

	return false;
}

// A rename within the watch comes as its two halves, back to back.
static b8 WatchExpectRename(DirectoryWatch* watch, const c8* from, const c8* to, b8 directory)
{
	if (!WatchExpect(watch, DirectoryChangeTypeRenamedFrom, from, directory))
		return false;

	DirectoryChange change;
	return DirectoryWatchNext(watch, &change, 0) && change.type == DirectoryChangeTypeRenamedTo && strcmp(change.path, to) == 0 && change.directory == directory;
}

static void WriteSmall(const c8* path, const c8* text)
{
	File file = 0;
	TOOL_ASSERT(FileOpen(&file, path, OpenModeNewOrOverwrite), "%s", ErrorMessage());
	TOOL_ASSERT(FileWrite(file, text, strlen(text)));
	FileClose(file);
}

static void CloseLater(void* data)
{
	ThreadSleep(100);
	FileClose(*(File*)data);
}

// A path another process holds is refused at once without a timeout, and goes through once it's let go within one.
// Only Windows locks files.
static void TestHeld()
{
#if TOOL_WINDOWS
	const c8* path = "tooltest_io/held.txt";
	WriteSmall(path, "old");

	File held = 0;
	File file = 0;
	TOOL_ASSERT(FileOpen(&held, path, OpenModeRead));
	TOOL_ASSERT(!FileOpen(&file, path, OpenModeRead, 0, 0) && file == 0);
	TOOL_ASSERT(!FileWriteAll(path, "new", 3, 0) && !TemporaryLeft("tooltest_io"));
	TOOL_ASSERT(!FileDelete(path, 0));

	Timepoint start = TimepointNow();
	TOOL_ASSERT(!FileDelete(path, 100));
	TOOL_ASSERT(NanosecondsSince(start) >= 100000000ll);

	Thread thread = ThreadCreate(CloseLater, &held);
	TOOL_ASSERT(FileWriteAll(path, "new", 3, 5000), "%s", ErrorMessage());
	ThreadJoin(thread);

	TOOL_ASSERT(Holds(path, "new"));
	TOOL_ASSERT(FileDelete(path));
#endif
}

static void TestWatch()
{
	TOOL_ASSERT(DirectoryCreate("tooltest_io/watch"));

	DirectoryWatch watch = {};
	DirectoryChange change;
	TOOL_ASSERT(DirectoryWatchOpen(&watch, "tooltest_io/watch", true, Allocator()), "%s", ErrorMessage());
	TOOL_ASSERT(!DirectoryWatchNext(&watch, &change, 0));

	// Files coming, changing, renamed and going.
	WriteSmall("tooltest_io/watch/one.txt", "1");
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeAdded, "one.txt", false));
	WriteSmall("tooltest_io/watch/one.txt", "11");
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeModified, "one.txt", false));
	TOOL_ASSERT(FileMove("tooltest_io/watch/one.txt", "tooltest_io/watch/two.txt"));
	TOOL_ASSERT(WatchExpectRename(&watch, "one.txt", "two.txt", false));
	TOOL_ASSERT(FileDelete("tooltest_io/watch/two.txt"));
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeRemoved, "two.txt", false));

	// New directories are watched as they come, with what was put in them before.
	TOOL_ASSERT(DirectoryCreate("tooltest_io/watch/sub/deep"));
	WriteSmall("tooltest_io/watch/sub/deep/three.txt", "3");
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeAdded, "sub", true));
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeAdded, "sub/deep", true));
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeAdded, "sub/deep/three.txt", false));

	// A moved directory reports from its new place.
	TOOL_ASSERT(FileMove("tooltest_io/watch/sub", "tooltest_io/watch/moved"));
	TOOL_ASSERT(WatchExpectRename(&watch, "sub", "moved", true));
	WriteSmall("tooltest_io/watch/moved/deep/three.txt", "33");
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeModified, "moved/deep/three.txt", false));
	TOOL_ASSERT(FileDelete("tooltest_io/watch/moved/deep/three.txt"));
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeRemoved, "moved/deep/three.txt", false));

	// Only whether anything changed.
	while (DirectoryWatchNext(&watch, &change, 200))
		;
	TOOL_ASSERT(!DirectoryWatchChanged(&watch, 0));
	WriteSmall("tooltest_io/watch/moved/four.txt", "4");
	TOOL_ASSERT(DirectoryWatchChanged(&watch, 3000));
	TOOL_ASSERT(!DirectoryWatchChanged(&watch, 200));
	DirectoryWatchClose(&watch);
	DirectoryWatchClose(&watch);
	TOOL_ASSERT(!DirectoryWatchNext(&watch, &change, 0));

	// Without recursion, only the directory's own entries.
	TOOL_ASSERT(DirectoryWatchOpen(&watch, "tooltest_io/watch/", false, Allocator()), "%s", ErrorMessage());
	WriteSmall("tooltest_io/watch/moved/deep/five.txt", "5");
	WriteSmall("tooltest_io/watch/six.txt", "6");
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeAdded, "six.txt", false));
	while (DirectoryWatchNext(&watch, &change, 200))
		TOOL_ASSERT(strchr(change.path, '/') == nullptr, "Unexpected change to %s", change.path);
	DirectoryWatchClose(&watch);

	// A watched directory going away ends its watch.
	TOOL_ASSERT(DirectoryCreate("tooltest_io/gone"));
	TOOL_ASSERT(DirectoryWatchOpen(&watch, "tooltest_io/gone", true, Allocator()), "%s", ErrorMessage());
	TOOL_ASSERT(DirectoryDelete("tooltest_io/gone"), "%s", ErrorMessage());
	TOOL_ASSERT(WatchExpect(&watch, DirectoryChangeTypeOverflow, "", false));
	TOOL_ASSERT(!DirectoryWatchNext(&watch, &change, 100));
	DirectoryWatchClose(&watch);

	TOOL_ASSERT(!DirectoryWatchOpen(&watch, "tooltest_io/missing", true, Allocator()) && watch.handle == 0);
	TOOL_ASSERT(!DirectoryWatchOpen(&watch, "tooltest_io/watch/six.txt", true, Allocator()) && watch.handle == 0);
}



void TestIO()
{
	TOOL_ASSERT(DirectoryDeleteTree(root), "%s", ErrorMessage());
	TOOL_ASSERT(!DirectoryExists(root));

	// Missing parents get created, and creating what exists succeeds.
	TOOL_ASSERT(DirectoryCreate("tooltest_io/a/b/c"));
	TOOL_ASSERT(DirectoryExists("tooltest_io/a") && DirectoryExists("tooltest_io/a/b/c"));
	TOOL_ASSERT(DirectoryCreate("tooltest_io/a/b/c/"));

	TestFiles();
	TestTemporaries();
	TestNames();
	TestPaths();
	TestListing();
	TestLongPaths();
	TestHeld();
	TestWatch();
	TestDeleteTree();

	TOOL_ASSERT(DirectoryDeleteTree(root), "%s", ErrorMessage());
	TOOL_ASSERT(!DirectoryExists(root));
	printf("IO: passed\n");
}
