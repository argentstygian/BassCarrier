#include "PlatformConsole.h"

#if defined(_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <shellapi.h>
 #include <fcntl.h>
 #include <io.h>
 #include <cstdio>
 #pragma comment(lib, "shell32.lib")
#endif

namespace basscarrier::console
{
    void prepare()
    {
       #if defined(_WIN32)
        _setmode (_fileno (stdout), _O_BINARY);
        _setmode (_fileno (stdin), _O_BINARY);
        SetConsoleOutputCP (CP_UTF8);
       #endif
    }

    std::vector<std::string> utf8Arguments (int argc, char** argv)
    {
        std::vector<std::string> result;

       #if defined(_WIN32)
        int count = 0;

        if (auto** wide = CommandLineToArgvW (GetCommandLineW(), &count))
        {
            for (int i = 1; i < count; ++i)
            {
                const auto size = WideCharToMultiByte (CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
                std::string arg ((size_t) (size > 0 ? size - 1 : 0), '\0');

                if (size > 1)
                    WideCharToMultiByte (CP_UTF8, 0, wide[i], -1, arg.data(), size, nullptr, nullptr);

                result.push_back (std::move (arg));
            }

            LocalFree (wide);
            return result;
        }
       #endif

        for (int i = 1; i < argc; ++i)
            result.emplace_back (argv[i]);

        return result;
    }
}
