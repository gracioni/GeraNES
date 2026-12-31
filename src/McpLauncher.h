#pragma once

#include <SDL_filesystem.h>
#include <filesystem>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

// Resolve beside the application, never through PATH or the client's working directory.
static int launchMcp(char** argv)
{
    char* base = SDL_GetBasePath();
    if(!base) {
        std::cerr << "Cannot determine the GeraNES executable directory\n";
        return EXIT_FAILURE;
    }
    const auto directory = std::filesystem::u8path(base);
    SDL_free(base);
#ifdef _WIN32
    (void)argv;
    const auto server = directory / "GeraNESMcp.exe";
    // Preserve the original quoting and inherited MCP pipes.
    std::wstring command = GetCommandLineW();
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    if(CreateProcessW(server.c_str(), command.data(), nullptr, nullptr, TRUE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        CloseHandle(process.hThread);
        DWORD status = EXIT_FAILURE;
        if(WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess, &status);
        CloseHandle(process.hProcess);
        return static_cast<int>(status);
    }
#else
    const auto server = directory / "GeraNESMcp";
    execv(server.c_str(), argv);
#endif
    std::cerr << "Cannot launch " << server << ". Keep both GeraNES executables together.\n";
    return EXIT_FAILURE;
}
