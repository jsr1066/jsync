#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

#include "database.h"
#include "file_ops.h"
#include "peer.h"
#include "wire.h"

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
                     "       %s info <path-to-database>\n"
                     "       %s --server\n"
                     "  create     create the SQLite database; ssh-connect is the remote user@host\n"
                     "  comment    set the comment describing the database, or show it\n"
                     "  add        add a file or directory (full pathnames) to be synced\n"
                     "  info       show the settings and sync tables of the database\n"
                     "  --server   run as the server (stdin/stdout carry the protocol);\n"
                     "             spawned over ssh by the client\n",
                     prog, prog, prog, prog, prog);
    }

    // jsync create <path-to-database> <ssh-connect>
    int cmd_create(int argc, char** argv)
    {
        if (argc != 2)
        {
            std::fprintf(stderr, "usage: jsync create <path-to-database> <ssh-connect>\n");
            return 2;
        }
        const std::string path = argv[0];
        Database db;
        if (auto r = db.create(path, argv[1]); !r)
        {
            std::fprintf(stderr, "jsync create: %s: %s\n", path.c_str(), r.error().err.c_str());
            return 1;
        }
        std::printf("created database %s\n", path.c_str());
        return 0;
    }

    // jsync comment <path-to-database> ["comment"]
    int cmd_comment(int argc, char** argv)
    {
        if (argc != 1 && argc != 2)
        {
            std::fprintf(stderr, "usage: jsync comment <path-to-database> [\"comment\"]\n");
            return 2;
        }
        const std::string path = argv[0];
        Database db;
        if (auto r = db.open(path); !r)
        {
            std::fprintf(stderr, "jsync comment: %s: %s\n", path.c_str(), r.error().err.c_str());
            return 1;
        }
        if (argc == 2)
        {
            if (auto r = db.set_comment(argv[1]); !r)
            {
                std::fprintf(stderr, "jsync comment: %s: %s\n", path.c_str(), r.error().err.c_str());
                return 1;
            }
            std::printf("set comment for %s\n", path.c_str());
            return 0;
        }
        auto comment = db.comment();
        if (!comment)
        {
            std::fprintf(stderr, "jsync comment: %s: %s\n", path.c_str(), comment.error().err.c_str());
            return 1;
        }
        std::printf("%s\n", comment->has_value() ? (*comment)->c_str() : "(no comment)");
        return 0;
    }

    // Drops trailing slashes, but leaves "/" alone.
    std::string strip_trailing_slash(std::string p)
    {
        while (p.size() > 1 && p.back() == '/')
        {
            p.pop_back();
        }
        return p;
    }

    // jsync add <path-to-database> <local-path> <remote-path>
    int cmd_add(int argc, char** argv)
    {
        if (argc != 3)
        {
            std::fprintf(stderr, "usage: jsync add <path-to-database> <local-path> <remote-path>\n");
            return 2;
        }
        const std::string path = argv[0];
        const std::string local = strip_trailing_slash(argv[1]);
        const std::string remote = strip_trailing_slash(argv[2]);
        if (local.empty() || local[0] != '/' || remote.empty() || remote[0] != '/')
        {
            std::fprintf(stderr, "jsync add: local-path and remote-path must be full pathnames\n");
            return 2;
        }

        Database db;
        if (auto r = db.open(path); !r)
        {
            std::fprintf(stderr, "jsync add: %s: %s\n", path.c_str(), r.error().err.c_str());
            return 1;
        }
        if (auto r = db.add(local, remote); !r)
        {
            std::fprintf(stderr, "jsync add: %s\n", r.error().err.c_str());
            return 1;
        }
        // Database::add has accepted it, so it is a directory or a regular file.
        std::printf("added %s %s = %s\n", std::filesystem::is_directory(local) ? "directory" : "file",
                    local.c_str(), remote.c_str());
        return 0;
    }

    // jsync info <path-to-database>
    int cmd_info(int argc, char** argv)
    {
        if (argc != 1)
        {
            std::fprintf(stderr, "usage: jsync info <path-to-database>\n");
            return 2;
        }
        const std::string path = argv[0];
        Database db;
        if (auto r = db.open(path); !r)
        {
            std::fprintf(stderr, "jsync info: %s: %s\n", path.c_str(), r.error().err.c_str());
            return 1;
        }
        auto settings = db.settings();
        if (!settings)
        {
            std::fprintf(stderr, "jsync info: %s: %s\n", path.c_str(), settings.error().err.c_str());
            return 1;
        }
        auto items = db.sync_items();
        if (!items)
        {
            std::fprintf(stderr, "jsync info: %s: %s\n", path.c_str(), items.error().err.c_str());
            return 1;
        }

        std::printf("Settings:\n");
        if (settings->empty())
        {
            std::printf("  (none)\n");
        }
        for (const auto& [key, value] : *settings)
        {
            std::printf("  %s = %s\n", key.c_str(), value.c_str());
        }

        std::printf("Sync:\n");
        if (items->empty())
        {
            std::printf("  (none)\n");
        }
        for (const SyncItem& item : *items)
        {
            std::printf("  %s = %s  [%s]", item.client_path.c_str(), item.server_path.c_str(),
                        item.directory ? "dir" : "file");
            for (size_t i = 0; i < item.excludes.size(); ++i)
            {
                std::printf("%s%s", i == 0 ? "  excludes: " : ", ", item.excludes[i].c_str());
            }
            std::printf("\n");
        }
        return 0;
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

    // Sends the terminating RSP-SCAN. Newlines in text are flattened so it always fits the wire.
    bool send_scan_response(Peer& peer, bool ok, std::string text)
    {
        for (char& c : text)
        {
            if (c == '\n' || c == FIELD_SEP)
            {
                c = ' ';
            }
        }
        std::vector<uint8_t> wire;
        return convertToWire(ScanResponse{ok, std::move(text)}, wire) && peer.send(wire.data(), wire.size());
    }

    // Answers a REQ-SCAN whose key/value pairs have already been read.
    int handle_scan(Peer& peer, std::map<std::string, std::string>& kv)
    {
        if (!kv.contains("directory"))
        {
            send_scan_response(peer, false, "expected REQ-SCAN with directory");
            return 1;
        }

        std::vector<std::string> excludes;
        if (auto it = kv.find("excludes"); it != kv.end())
        {
            size_t pos = 0;
            const std::string& v = it->second;
            while (pos <= v.size())
            {
                size_t end = v.find(EXCLUDE_SEP, pos);
                if (end == std::string::npos)
                {
                    end = v.size();
                }
                if (end > pos)
                {
                    excludes.push_back(v.substr(pos, end - pos));
                }
                pos = end + 1;
            }
        }

        FileOps ops;
        std::vector<ScanInfo> results;
        if (auto r = ops.scan(kv["directory"], excludes, results); !r)
        {
            send_scan_response(peer, false, r.error().err);
            return 1;
        }

        for (const ScanInfo& info : results)
        {
            std::vector<uint8_t> wire;
            if (!convertToWire(info, wire) || !peer.send(wire.data(), wire.size()))
            {
                return 1;
            }
        }
        if (!send_scan_response(peer, true, ""))
        {
            return 1;
        }
        spdlog::info("scan sent {} entries", results.size());
        return 0;
    }

    // Server loop: answers requests until the client disconnects or the stream breaks.
    int serve(Peer& peer)
    {
        for (;;)
        {
            std::string command;
            std::map<std::string, std::string> kv;
            std::vector<uint8_t> chunk;
            if (!read_command(peer, command, kv, chunk))
            {
                return 0; // EOF: the client is done
            }
            if (command == "REQ-SCAN")
            {
                if (handle_scan(peer, kv) != 0)
                {
                    return 1;
                }
            }
            else if (command == "REQ-META")
            {
                if (!peer.handle_meta(kv))
                {
                    return 1;
                }
            }
            else if (command == "REQ-READ")
            {
                if (!peer.handle_read(kv))
                {
                    return 1;
                }
            }
            else if (command == "REQ-WRITE")
            {
                if (!peer.handle_write(kv))
                {
                    return 1;
                }
            }
            else
            {
                spdlog::error("serve: unexpected command {}", command);
                return 1;
            }
        }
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

    // jsync --server: spawned by the client over ssh; answers requests on stdin/stdout.
    Peer peer;
    if (!peer.accept())
    {
        return 1;
    }
    return serve(peer);
}
