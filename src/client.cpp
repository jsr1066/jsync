#include "client.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "database.h"

namespace jsync_ns
{
    namespace
    {
        // Drops trailing slashes, but leaves "/" alone.
        std::string strip_trailing_slash(std::string p)
        {
            while (p.size() > 1 && p.back() == '/')
            {
                p.pop_back();
            }
            return p;
        }

        // Appends ".sq3" unless the name already ends with it.
        std::string db_path(const std::string& name)
        {
            constexpr const char* ext = ".sq3";
            if (std::filesystem::path(name).extension() != ext)
            {
                return name + ext;
            }
            return name;
        }
    }

    // jsync create <path-to-database> <ssh-connect>
    int cmd_create(int argc, char** argv)
    {
        if (argc != 2)
        {
            std::fprintf(stderr, "usage: jsync create <path-to-database> <ssh-connect>\n");
            return 2;
        }
        const std::string path = db_path(argv[0]);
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
        const std::string path = db_path(argv[0]);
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

    // jsync add <path-to-database> <local-path> <remote-path>
    int cmd_add(int argc, char** argv)
    {
        if (argc != 3)
        {
            std::fprintf(stderr, "usage: jsync add <path-to-database> <local-path> <remote-path>\n");
            return 2;
        }
        const std::string path = db_path(argv[0]);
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

    // jsync add-exclude <path-to-database> <client-path> <regex>
    int cmd_add_exclude(int argc, char** argv)
    {
        if (argc != 3)
        {
            std::fprintf(stderr, "usage: jsync add-exclude <path-to-database> <client-path> <regex>\n");
            return 2;
        }
        const std::string path = db_path(argv[0]);
        const std::string client = strip_trailing_slash(argv[1]);
        const std::string regex = argv[2];

        Database db;
        if (auto r = db.open(path); !r)
        {
            std::fprintf(stderr, "jsync add-exclude: %s: %s\n", path.c_str(), r.error().err.c_str());
            return 1;
        }
        auto items = db.sync_items();
        if (!items)
        {
            std::fprintf(stderr, "jsync add-exclude: %s: %s\n", path.c_str(), items.error().err.c_str());
            return 1;
        }
        const SyncItem* found = nullptr;
        for (const SyncItem& item : *items)
        {
            if (item.client_path == client)
            {
                found = &item;
                break;
            }
        }
        if (!found)
        {
            std::fprintf(stderr, "jsync add-exclude: %s is not in the sync table\n", client.c_str());
            return 1;
        }
        std::vector<std::string> excludes = found->excludes;
        if (std::find(excludes.begin(), excludes.end(), regex) != excludes.end())
        {
            std::printf("exclude %s already set for %s\n", regex.c_str(), client.c_str());
            return 0;
        }
        excludes.push_back(regex);
        if (auto r = db.set_excludes(client, excludes); !r)
        {
            std::fprintf(stderr, "jsync add-exclude: %s\n", r.error().err.c_str());
            return 1;
        }
        std::printf("added exclude %s to %s\n", regex.c_str(), client.c_str());
        return 0;
    }

    // jsync show-excludes <path-to-database>
    int cmd_show_excludes(int argc, char** argv)
    {
        if (argc != 1)
        {
            std::fprintf(stderr, "usage: jsync show-excludes <path-to-database>\n");
            return 2;
        }
        const std::string path = db_path(argv[0]);
        Database db;
        if (auto r = db.open(path); !r)
        {
            std::fprintf(stderr, "jsync show-excludes: %s: %s\n", path.c_str(), r.error().err.c_str());
            return 1;
        }
        auto items = db.sync_items();
        if (!items)
        {
            std::fprintf(stderr, "jsync show-excludes: %s: %s\n", path.c_str(), items.error().err.c_str());
            return 1;
        }
        bool any = false;
        for (const SyncItem& item : *items)
        {
            if (item.excludes.empty())
            {
                continue;
            }
            any = true;
            std::printf("%s\n", item.client_path.c_str());
            for (const std::string& rx : item.excludes)
            {
                std::printf("  %s\n", rx.c_str());
            }
        }
        if (!any)
        {
            std::printf("(no excludes)\n");
        }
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
        const std::string path = db_path(argv[0]);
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
}
