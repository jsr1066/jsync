#pragma once

namespace jsync_ns
{
    // The client-side commands of the jsync command line. Each takes the
    // arguments after the command name (argv[0] is <path-to-database>) and
    // returns the process exit code: 0 on success, 1 on failure, 2 on a usage
    // error.

    // jsync create <path-to-database> <ssh-connect>
    int cmd_create(int argc, char** argv);

    // jsync comment <path-to-database> ["comment"]
    int cmd_comment(int argc, char** argv);

    // jsync add <path-to-database> <local-path> <remote-path>
    int cmd_add(int argc, char** argv);

    // jsync add-exclude <path-to-database> <client-path> <regex>
    int cmd_add_exclude(int argc, char** argv);

    // jsync show-excludes <path-to-database>
    int cmd_show_excludes(int argc, char** argv);

    // jsync info <path-to-database>
    int cmd_info(int argc, char** argv);
}
