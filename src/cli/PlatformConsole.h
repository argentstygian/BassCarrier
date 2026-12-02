#pragma once

#include <string>
#include <vector>

namespace basscarrier::console
{
    /** Puts stdin and stdout in binary mode (decoded payloads and message files are raw bytes) and, on
        Windows, switches the console to UTF-8 so messages print as written. */
    void prepare();

    /** The command-line arguments after the program name, as UTF-8. On Windows they are read through
        the wide-character API, because argv loses anything outside the current code page. */
    std::vector<std::string> utf8Arguments (int argc, char** argv);
}
