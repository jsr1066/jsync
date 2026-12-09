#pragma once

#include <string>
#include <vector>

#include "structs.h"

namespace jsync_ns
{
    class FileOps
    {
    public:
        ExpectBool scan(const std::string& directory, const std::vector<std::string>& excludes, std::vector<ScanInfo>& results);

        // Computes the SHA-1 of directory/rpath; hash receives 40 lowercase hex chars.
        ExpectBool hash(const std::string& directory, const std::string& rpath, std::string& hash);

        // Fills the metadata of directory/rpath: size, mtime, permission and the
        // SHA-1, all taken from one open of the file. out.directory and out.rpath
        // are set; out.status and out.text are left untouched. An error is
        // returned if the file can't be read or changes size while being hashed.
        ExpectBool meta(const std::string& directory, const std::string& rpath, MetaResponse& out);

        // Opens directory/rpath for reading. The returned context owns the fd
        // and closes it when destroyed.
        ExpectIOContext ropen(const std::string& directory, const std::string& rpath);

        // Fills chunk with the next up to MAX_CHUNK bytes. Returns true if the
        // chunk holds data (call again for more), false at EOF (chunk_size == 0).
        // Updates the running hash in context. The chunk that reaches the end of
        // the file (and the EOF chunk) has chunk.last set, and the file's SHA-1
        // is then stored in context.hash.
        ExpectBool read(IOContext& context, Chunk& chunk);

        // Opens a temp file next to directory/rpath for writing (creating parent
        // directories as needed). The file must end up total_size bytes long with
        // SHA-1 expected_hash; if expected_hash is empty the hash is not verified
        // by write() (the caller checks context.hash later). The mtime (whole seconds) and permission bits are
        // applied once the hash verifies, so the renamed file carries the source's.
        // The setuid, setgid and sticky bits are never applied.
        // The returned context owns the fd and closes it when destroyed.
        ExpectIOContext wopen(const std::string& directory, const std::string& rpath,
                              size_t total_size, const std::string& expected_hash, time_t mtime, int permission);

        // Appends the data in chunk to the temp file and updates the running hash.
        // Returns true if more data is expected. Once total_size bytes have been
        // written it stores the SHA-1 in context.hash, verifies it, sets the mtime and permission and returns false; on a mismatch the temp
        // file is removed and an error is returned.
        ExpectBool write(IOContext& context, const Chunk& chunk);

        // Renames the tempfile to the proper name
        ExpectBool rename(const std::string& directory, const std::string& rpath);
    };
}

