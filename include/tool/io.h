#ifndef _TOOL_IO_H
#define _TOOL_IO_H

#include "basics.h"
#include "memory.h"
#include "temporal.h"



//~ File IO
//
// Paths are UTF-8 with '/' separators on every platform, and relative ones start from the working directory. On
// Windows, '\' works too, and paths past the old 260-character limit work. Paths are limited to 1023 bytes, and on
// Windows to 1023 characters once made absolute. Functions that can fail return false and record why in the
// thread's error record (error.h).
//
// On Windows, another process can hold a path for a moment (a virus scanner, the search indexer, a file pending
// deletion) and refuse what touches it. Functions taking 'timeout' try again until that many milliseconds have
// passed, then fail; 0 tries once. A refusal that is no passing hold, such as a read-only file, also waits it out.
// Elsewhere files aren't locked, and 'timeout' goes unused.
//
// On the web, paths lead into Emscripten's virtual file system: preloaded files are there before main runs, and
// files written elsewhere last until the page closes.



namespace Tool
{
	//- Constants

	// Milliseconds a function taking 'timeout' keeps trying a path another process holds, unless told otherwise.
	constexpr u32 fileRetryTimeout = 1000;



	//- Types

	// An open file. 0 for none.
	typedef u64 File;

	// The position starts at 0, or at the end of the file for the Append modes. Every mode but Read can also read.
	enum OpenMode
	{
		OpenModeRead,              // Read only. Fails if the file doesn't exist
		OpenModeNew,               // Fails if the file exists
		OpenModeNewOrAppend,       // Creates the file, or opens it at the end if it exists
		OpenModeNewOrOverwrite,    // Creates the file, or empties it if it exists
		OpenModeAppendExisting,    // Fails if the file doesn't exist. Opens it at the end
		OpenModeOverwriteExisting, // Fails if the file doesn't exist. Empties it
		OpenModeEditExisting,      // Fails if the file doesn't exist. Keeps its contents
	};

	enum OpenFlags
	{
		OpenFlagsUnbuffered = 1 << 0, // Skips the system's cache. Reads and writes must then be aligned to sectors. Ignored on the web
		OpenFlagsShareRead = 1 << 2,  // Lets others open the file to read while it's open. Only Windows locks files
		OpenFlagsShareWrite = 1 << 3, // Lets others open the file to write while it's open. Only Windows locks files
	};

	// A link's info describes what it points at on Unix, and the link itself on Windows, with a size of 0.
	struct PathInfo
	{
		u64 size;                 // Bytes. 0 for directories
		SystemTimepoint modified; // Last write, UTC
		b8 directory;             // A directory, or a link to one
		b8 link;                  // A symbolic link, or on Windows a junction too
	};

	// Lists a directory's entries, one per DirectoryNext, without '.' and '..', in no particular order.
	struct DirectoryIterator
	{
		u64 handle; // Internal
		u32 state;  // Internal

		// The current entry
		PathInfo info;
		c8 name[1024]; // The entry's name alone, UTF-8
	};

	enum DirectoryChangeType
	{
		DirectoryChangeTypeAdded,       // Created, or moved in from outside the watch
		DirectoryChangeTypeRemoved,     // Deleted, or moved out of the watch
		DirectoryChangeTypeModified,    // A file's contents or attributes written. Can come many times for one save
		DirectoryChangeTypeRenamedFrom, // The old path of a rename within the watch. Its RenamedTo comes next
		DirectoryChangeTypeRenamedTo,   // The new path of the RenamedFrom just before it
		DirectoryChangeTypeOverflow,    // Changes were lost. Look again at everything under the watched directory
	};

	struct DirectoryChange
	{
		DirectoryChangeType type;
		b8 directory;  // The path is a directory. False for removed paths where the system doesn't say
		c8 path[1024]; // Relative to the watched directory, UTF-8 with '/'. Empty for Overflow
	};

	// Reports changes under a directory, one per DirectoryWatchNext. Zeroed is closed.
	struct DirectoryWatch
	{
		u64 handle; // Internal
	};



	//- Functions

	//~ Open files

	b8 FileOpen(File* outFile, const c8* path, OpenMode mode, u32 flags = 0, u32 timeout = fileRetryTimeout);
	void FileClose(File file);

	u64 FileSize(File file);
	u64 FilePosition(File file);
	b8 FileSeek(File file, u64 position); // From the start. Seek to FileSize for the end

	// Reads until 'size' bytes or the end of the file. 'outRead' receives the bytes read, short only at the end.
	b8 FileRead(File file, void* destination, u64 size, u64* outRead = nullptr);
	b8 FileWrite(File file, const void* source, u64 size); // Writes all of it, or fails
	b8 FileFlush(File file);                                // Waits until what's written is on the disk

	//~ Whole files

	// Reads a file into one allocation from 'allocator', with a zero byte after the contents for use as text.
	b8 FileReadAll(const c8* path, void** outData, u64* outSize, MemoryAllocator allocator, u32 timeout = fileRetryTimeout);

	// Writes a file in full. It goes to a temporary file first, which then replaces the file, so a crash or power
	// loss leaves either the old contents or the new, never part of either. The temporary is beside it, named
	// "<path>.<8 hex digits>.tmp" afresh for each write, a long name cut to fit, never a name a file already has.
	// 'timeout' covers both steps.
	// Not 'durable', it doesn't wait for the disk before replacing, often milliseconds sooner: a crash still leaves old
	// or new, but a power loss can leave the file empty or cut short, for what can be made again.
	b8 FileWriteAll(const c8* path, const void* data, u64 size, u32 timeout = fileRetryTimeout, b8 durable = true);

	// As FileWriteAll, unless the file already holds exactly 'data': then it is left as it is, its time of change too,
	// so what watches it or builds from it sees nothing new.
	b8 FileWriteAllIfDifferent(const c8* path, const void* data, u64 size, u32 timeout = fileRetryTimeout);

	// Copies the file at 'from' over whatever file is at 'to', replacing it as FileWriteAll does, in pieces without
	// allocating. A 'to' already holding the same bytes is left as it is, its time of change too. 'to's directory must
	// exist. Only the bytes are copied: a new file's permissions are the system's defaults, so on Unix a copied
	// executable can't run until made so. 'timeout' covers the whole copy.
	b8 FileCopy(const c8* from, const c8* to, u32 timeout = fileRetryTimeout);

	//~ Paths

	b8 PathInfoGet(const c8* path, PathInfo* outInfo); // False if nothing is there
	b8 FileExists(const c8* path);                     // A file, not a directory
	b8 DirectoryExists(const c8* path);

	b8 FileDelete(const c8* path, u32 timeout = fileRetryTimeout);
	b8 FileMove(const c8* from, const c8* to, u32 timeout = fileRetryTimeout); // Files or directories, on the same drive. Replaces a file at 'to' in one step

	b8 DirectoryCreate(const c8* path, u32 timeout = fileRetryTimeout); // Creates missing parents too. True if it already exists
	b8 DirectoryDelete(const c8* path, u32 timeout = fileRetryTimeout); // Empty directories only

	// Deletes a directory and everything in it, as much as it can: what fails stays, and the rest goes. A link, inside
	// or at 'path', is deleted itself, never what it points at. True once nothing is at 'path', as when nothing was;
	// otherwise false, with the last failure's reason recorded. A file at 'path' fails and stays. 'timeout' is for
	// each path it deletes.
	b8 DirectoryDeleteTree(const c8* path, u32 timeout = fileRetryTimeout);

	// The running executable's own file. False on the web, where there is none.
	b8 PathExecutable(c8* outPath, u32 capacity);

	// The directory holding the running executable, without a trailing '/'. "/" on the web.
	b8 PathExecutableDirectory(c8* outPath, u32 capacity);

	// The system's directory for what programs keep for the user, each in a folder of its own there, without a
	// trailing '/': %LOCALAPPDATA% on Windows, elsewhere $XDG_DATA_HOME or else $HOME/.local/share. False if the
	// system says nothing of where it is.
	b8 PathUserData(c8* outPath, u32 capacity);

	// 'path' made absolute against the working directory, with '/' separators, "." and ".." taken out and no trailing
	// '/' but a root's. Worked out from the text alone: the path needn't exist, and links aren't followed.
	b8 PathAbsolute(const c8* path, c8* outPath, u32 capacity);

	// 'text', such as a title, made a name any system lets a file or directory take: control characters and
	// / \ : * ? " < > | dropped, then the dots and spaces it would end with; cut to 255 bytes between UTF-8 characters;
	// and a Windows device name (CON, NUL, COM1, LPT1...), with an extension or not, given a '_' after it ("CON_.txt").
	// Empty where nothing is left.
	void PathNameMake(const c8* text, c8* outName, u32 capacity);

	//~ Directory listing
	// DirectoryIterator iterator;
	// if (DirectoryOpen(&iterator, "assets"))
	// {
	//     while (DirectoryNext(&iterator))
	//         Use(iterator.name, iterator.info);
	//     DirectoryClose(&iterator);
	// }

	b8 DirectoryOpen(DirectoryIterator* iterator, const c8* path, u32 timeout = fileRetryTimeout);
	b8 DirectoryNext(DirectoryIterator* iterator); // Steps to the next entry. False when there are no more
	void DirectoryClose(DirectoryIterator* iterator);

	//~ Watching directories
	// Changes come in the order the system reports them. Take them as hints of where to look: a path can be reported
	// more than once, a move between directories can come as Removed and Added rather than a rename, and writes are
	// reported as they happen, so whether a file is complete is for the caller to judge. A directory doesn't report
	// Modified when its entries change, as they report themselves. Windows and Linux only: elsewhere, opening fails.
	//
	// DirectoryWatch watch = {};
	// if (DirectoryWatchOpen(&watch, "assets", true, Allocator()))
	// {
	//     DirectoryChange change;
	//     while (DirectoryWatchNext(&watch, &change)) // Each frame, say
	//         Use(change.type, change.path);
	//     ...
	//     DirectoryWatchClose(&watch);
	// }

	// Starts collecting changes to 'path' and, if 'recursive', to everything below it. 'allocator' holds the watch's
	// buffers, and on Linux a record per directory watched, which grows as directories are added.
	b8 DirectoryWatchOpen(DirectoryWatch* watch, const c8* path, b8 recursive, MemoryAllocator allocator);

	// Gives the next change, waiting up to 'timeout' milliseconds for one. False when none came. If the watched
	// directory itself goes away or can't be read anymore, an Overflow comes, the reason is recorded, and the watch
	// reports nothing more.
	b8 DirectoryWatchNext(DirectoryWatch* watch, DirectoryChange* outChange, u32 timeout = 0);

	// True if anything changed, for callers that look again themselves rather than follow each path. Waits up to
	// 'timeout' milliseconds for the first change, then takes every change already there.
	b8 DirectoryWatchChanged(DirectoryWatch* watch, u32 timeout = 0);

	void DirectoryWatchClose(DirectoryWatch* watch);
} //namespace Tool

#endif //_TOOL_IO_H
