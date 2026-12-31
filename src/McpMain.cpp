#define SDL_MAIN_HANDLED
#include <cstdlib>
#include "CommandLineArgs.h"
#include "AppBootstrap.h"
#include "McpServer.h"

using namespace GeraNES;

using namespace CommandLineArgs;

int main(int argc, char* argv[])
{
    const std::filesystem::path originalCwd = std::filesystem::current_path();
    if(argc >= 2 && std::string(argv[1]) == "--mcp") {
        if(argc < 3) return EXIT_FAILURE;
        int port = 0;
        bool router = false;
        for(int i=3;i<argc;++i) {
            std::string option=argv[i];
            if(option=="--mcp-router") router=true;
            else if(option=="--mcp-http" && i+1<argc) {
                unsigned value=0;
                if(!parseUintArg(argv[++i],value) || !value || value>65535) return EXIT_FAILURE;
                port=int(value);
            } else return EXIT_FAILURE;
        }
        const auto path = resolveInputPath(originalCwd, argv[2]);
        std::ostream protocol(std::cout.rdbuf());
        std::cout.rdbuf(std::cerr.rdbuf());
        AppBootstrap::initializeAppEnvironment(argv[0]);
        return McpServer::run(path.string(), protocol, port, router);
    }
    return EXIT_FAILURE;
}
