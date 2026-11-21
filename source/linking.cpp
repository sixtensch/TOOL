
#include "basics.h"
#include "linking.h"
#include "error.h"
#include "text.h"

//#include <stdio.h>

#if TOOL_WINDOWS
#include <Windows.h>
#endif

#if TOOL_UNIX
#include <dlfcn.h>
#endif

namespace Tool
{
    
    //- Module
    
    //~ Module Windows implementation
    
#if TOOL_WINDOWS
    
    // 'prefix', the name and ".dll", loaded by its UTF-16 path
    static Module ModuleLoadWide(const c8* prefix, const c8* filename)
    {
        StringBuilder builder = {};
        StringBuilderInit(&builder, Allocator());
        StringBuilderAdd(&builder, prefix);
        StringBuilderAdd(&builder, filename);
        StringBuilderAdd(&builder, ".dll");

        s16 wide = S16FromS8(StringBuilderString(&builder), Allocator());
        StringBuilderDeInit(&builder);

        Module module = wide.str != nullptr ? LoadLibraryW((wchar_t*)wide.str) : nullptr;
        DWORD error = GetLastError();
        AllocatorDealloc(Allocator(), wide.str);
        SetLastError(error);
        return module;
    }

    Module ModuleLoad(const c8* filename, bool lazy)
    {
        Module module = ModuleLoadWide("", filename);
        if (module != nullptr)
            return module;

        // A file that exists but fails to load (e.g. a bad image) is the error worth reporting
        DWORD error = GetLastError();

        module = ModuleLoadWide("lib", filename);

        if (module == nullptr && error == ERROR_MOD_NOT_FOUND)
        {
            error = GetLastError();
        }

        if (module != nullptr)
        {
            return module;
        }
        
        TOOL_FAIL_WINDOWS_CODE(error);
        return nullptr;
    }
    
    void ModuleUnload(Module module)
    {
        b32 result = FreeLibrary((HMODULE)module);
        TOOL_ASSERT(result, "Could not unload Module (Windows error %lu)", GetLastError());
    }
    
    void* ModuleGetSymbol(Module module, const c8* name)
    {
        void* symbol = (void*)GetProcAddress((HMODULE)module, name);
        
        if (symbol == nullptr)
        {
            TOOL_FAIL_WINDOWS();
        }
        
        return symbol;
    }
    
#endif // TOOL_WINDOWS
    
    //~ Module Unix implementation
    
#if TOOL_UNIX
    
    Module ModuleLoad(const c8* filename, bool lazy)
    {
        StringBuilder builder = {};
        StringBuilderInit(&builder, Allocator(), CStr8Size(filename) + sizeof("./lib.so"));

        // An absolute path is the file itself, so it takes neither prefix
        if (filename[0] != '/')
        {
            StringBuilderAdd(&builder, "./lib");
            StringBuilderAdd(&builder, filename);
            StringBuilderAdd(&builder, ".so");

            //printf("Trying to open %s\n", builder.str);
            Module prefixed = dlopen(builder.str, (lazy ? RTLD_LAZY : RTLD_NOW) | RTLD_LOCAL);

            if (prefixed != nullptr)
            {
                StringBuilderDeInit(&builder);
                return prefixed;
            }

            StringBuilderReset(&builder);
            StringBuilderAdd(&builder, "./");
        }

        StringBuilderAdd(&builder, filename);
        StringBuilderAdd(&builder, ".so");

        //printf("Trying to open %s\n", builder.str);
        Module module = dlopen(builder.str, (lazy ? RTLD_LAZY : RTLD_NOW) | RTLD_LOCAL);

        StringBuilderDeInit(&builder);
        
        if (module != nullptr)
        {
            return module;
        }
        
        TOOL_FAIL("%s", dlerror());
        return nullptr;
    }
    
    void ModuleUnload(Module module)
    {
        i32 result = dlclose(module);
        TOOL_ASSERT(result == 0, "Could not unload Module: %s", dlerror());
    }
    
    void* ModuleGetSymbol(Module module, const c8* name)
    {
        // Clear previous error state
        dlerror();
        
        void* symbol = dlsym(module, name);
        
        const c8* error = dlerror();
        if (error != nullptr)
        {
            TOOL_FAIL("%s", error);
            return nullptr;
        }
        
        return symbol;
    }
    
#endif // TOOL_UNIX
    
}
