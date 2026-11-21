
#include "basics.h"

#include <cstring>

#if TOOL_WINDOWS
#include <Windows.h>
#endif

#if TOOL_UNIX

#endif



// TODO(crazy): Extend these to work on Linux and MacOS

namespace Tool
{
    void Copy(void* destination, const void* source, u64 size)
    {
#if TOOL_WINDOWS
        CopyMemory(destination, source, size);
#endif
        
#if TOOL_UNIX
        memcpy(destination, source, size);
#endif
    }
    
    void Copy(void* destination, const void* source, u64 count, u64 size)
    {
        Copy(destination, source, count * size);
    }

    void Fill(void* destination, u8 value, u64 size)
    {
        memset(destination, value, size);
    }

    void Zero(void* destination, u64 size)
    {
        memset(destination, 0, size);
    }

    void Zero(void* destination, u64 count, u64 size)
    {
        memset(destination, 0, count * size);
    }

    b8 MemoryEqual(const void* a, const void* b, u64 size)
    {
        return size == 0 || memcmp(a, b, size) == 0;
    }
}
