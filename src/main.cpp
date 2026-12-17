#include <cstdio>
#include <cstring>

#include "client.h"
#include "server.h"

using namespace jsync_ns;

namespace
{
    struct Options
    {
        bool server = false;
    };

    void usage(const char* prog)
    {
        std::fprintf(stderr,
                     "usage: %s create <path-to-database> <ssh-connect>\n"
                     "       %s comment <path-to-database> [\"comment\"]\n"
                     "       %s add <path-to-database> <local-path> <remote-path>\n"
                     "       %s add-exclude <path-to-database> <client-path> <regex>\n"
                     "       %s show-excludes <path-to-database>\n"
                     "       %s info <path-to-database>\n"
                     "       %s --server\n"
                     "  create     create the SQLite database; ssh-connect is the remote user@host\n"
                     "  comment    set the comment describing the database, or show it\n"
                     "  add        add a file or directory (full pathnames) to be synced\n"
                     "  add-exclude   add an exclude regex to a synced directory\n"
                     "  show-excludes show all excludes\n"
                     "  info       show the settings and sync tables of the database\n"
                     "  --server   run as the server (stdin/stdout carry the protocol);\n"
                     "             spawned over ssh by the client\n",
                     prog, prog, prog, prog, prog, prog, prog);
    }

    bool parse_args(int argc, char** argv, Options& opts)
    {
        for (int i = 1; i < argc; ++i)
        {
            if (std::strcmp(argv[i], "--server") == 0)
            {
                opts.server = true;
            }
            else
            {
                std::fprintf(stderr, "unknown argument: %s\n", argv[i]);
                return false;
            }
        }
        return true;
    }
}

int main(int argc, char** argv)
{
    if (argc > 1 && std::strcmp(argv[1], "create") == 0)
    {
        return cmd_create(argc - 2, argv + 2);
    }
    if (argc > 1 && std::strcmp(argv[1], "comment") == 0)
    {
        return cmd_comment(argc - 2, argv + 2);
    }
    if (argc > 1 && std::strcmp(argv[1], "add") == 0)
    {
        return cmd_add(argc - 2, argv + 2);
    }
    if (argc > 1 && std::strcmp(argv[1], "add-exclude") == 0)
    {
        return cmd_add_exclude(argc - 2, argv + 2);
    }
    if (argc > 1 && std::strcmp(argv[1], "show-excludes") == 0)
    {
        return cmd_show_excludes(argc - 2, argv + 2);
    }
    if (argc > 1 && std::strcmp(argv[1], "info") == 0)
    {
        return cmd_info(argc - 2, argv + 2);
    }
    if (argc > 1 && argv[1][0] != '-')
    {
        std::fprintf(stderr, "unknown command: %s\n", argv[1]);
        usage(argv[0]);
        return 2;
    }

    Options opts;
    if (!parse_args(argc, argv, opts))
    {
        usage(argv[0]);
        return 2;
    }

    if (!opts.server)
    {
        usage(argv[0]);
        return 2;
    }

    return run_server();
}
