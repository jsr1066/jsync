#pragma once

#include <cstddef>
#include <ctime>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

#include "sha1.h"

namespace jsync_ns
{
    // How Error::ecode is to be interpreted.
    enum class ErrorKind
    {
        Errno,  // an errno value (EINVAL, ENOENT, ...)
        Sqlite, // an SQLite result code (SQLITE_CANTOPEN, ...), possibly extended
        Regex,  // a std::regex_constants::error_type value (error_paren, ...)
    };

    struct Error
    {
        std::string err;
        int ecode;
        ErrorKind kind;
    };

    /*****************************************************************************
     * SQLite database structures
     */
    // A row of the sync table: a file or directory to be synchronized.
    struct SyncItem
    {
        std::string client_path;
        std::string server_path;
        bool directory;
        std::vector<std::string> excludes; // regexes of files to skip (directories only)
    };

    // A row of the files table: the metadata of a file in a synchronized
    // directory as of the last sync. hash is empty if not yet known.
    struct FileRecord
    {
        std::string rpath;
        std::string hash;
        long long size = 0;
        long long mtime = 0;
        int permissions = 0;
    };

    // What Scan::plan decides to do about one file of a synchronized directory.
    enum class ActionType
    {
        ReadFromServer, // copy server -> local
        WriteToServer,  // copy local -> server
        DeleteLocal,
        DeleteServer,
        Conflict,       // changed on both sides (or changed on one and deleted on the other)
    };

    struct Action
    {
        ActionType type;
        std::string client_path; // the sync item (directory) the file belongs to
        std::string server_path;
        std::string rpath;       // relative to the directory
    };

    /********************************************************************************
     * In memory representation of the wire protocol
     * These structures are used to pass to convertToWire() and convertFromWire()
     */
    // REQ-SCAN: the server directory to scan and regexes of files to skip.
    struct ScanRequest
    {
        std::string directory;
        std::vector<std::string> excludes;
    };

    // DATA-SCAN
    struct ScanInfo
    {
        std::string directory;
        std::string rpath;
        int permission;
        size_t size;
        time_t mtime;
    };

    // RSP-SCAN: the final message of a scan.
    struct ScanResponse
    {
        bool ok = true;
        std::string text;
    };

    // File Meta data request
    struct MetaRequest
    {
        std::string directory;
        std::string rpath;
    };

    // File Meta data response. status is "complete" or "fail"; hash, mtime,
    // permission and size are only sent when complete, text only on fail.
    struct MetaResponse
    {
        std::string directory;
        std::string rpath;
        std::string hash;
        time_t mtime = 0;
        int permission = 0;
        size_t size = 0;
        std::string status = "complete";
        std::string text;
    };

    // REQ-READ: asks the server for a file.
    struct ReadRequest
    {
        std::string directory;
        std::string rpath;
    };

    // RSP-READ: the final message of a file read. hash, mtime and permission are
    // only sent when ok; text only when not ok.
    struct ReadResponse
    {
        std::string directory;
        std::string rpath;
        bool ok = true;
        std::string hash;
        time_t mtime = 0;
        int permission = 0;
        std::string text;
    };

    // REQ-WRITE: asks the server to receive a file of total_size bytes. The server
    // verifies hash and then applies mtime and permission to the file.
    struct WriteRequest
    {
        std::string directory;
        std::string rpath;
        std::string hash;
        size_t total_size = 0;
        time_t mtime = 0;
        int permission = 0;
    };

    // RSP-WRITE: the final message of a file write. text only when not ok.
    struct WriteResponse
    {
        std::string directory;
        std::string rpath;
        bool ok = true;
        std::string text;
    };

    constexpr size_t MAX_CHUNK = 1024*512;

    struct Chunk
    {
        std::string directory;
        std::string rpath;
        size_t total_size;
        size_t chunk_size;
        time_t mtime = 0; // modification time of the file being read
        int permission = 0; // permission bits of the file being read
        // The final chunk of the file (status=complete on the wire). Set by
        // FileOps::read on the chunk that reaches total_size (or the EOF chunk).
        bool last = false;
        char bytes[MAX_CHUNK];
    };

    /************************************************************************
     * IOContext for the peer class
     */
    // Owns a file descriptor and closes it on destruction. Move-only; a
    // moved-from holder is inert (fd == -1). fd is public so callers can use and
    // reset it directly.
    struct FdHolder
    {
        int fd = -1;

        FdHolder() = default;
        FdHolder(const FdHolder&) = delete;
        FdHolder& operator=(const FdHolder&) = delete;
        FdHolder(FdHolder&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
        FdHolder& operator=(FdHolder&& other) noexcept
        {
            if (this != &other)
            {
                reset();
                fd = std::exchange(other.fd, -1);
            }
            return *this;
        }
        ~FdHolder() { reset(); }

        void reset()
        {
            if (fd >= 0)
            {
                ::close(fd);
            }
            fd = -1;
        }
    };

    // State for reading or writing a file chunk by chunk. The inherited fd is
    // closed on destruction, so the context is move-only (moves are defaulted).
    struct IOContext : FdHolder
    {
        std::string directory;
        std::string rpath;
        size_t total_size = 0;

        // Modification time (whole seconds). ropen fills it from the file; wopen
        // takes it from the caller and write() applies it to the temp file.
        time_t mtime = 0;
        // Permission bits (st_mode & 07777), handled like mtime.
        int permission = 0;

        // The bytes and running hash accumulated so far (read and write). Write
        // only: the hash the finished file must have, and the temp file being
        // written.
        std::string expected_hash;
        size_t bytes_done = 0;
        Sha1 sha;
        std::string temp_path;

        // SHA-1 of the whole file, set by FileOps::read and FileOps::write once
        // the file is complete.
        std::string hash;
    };

    using ExpectBool = std::expected<bool, Error>;
    using ExpectIOContext = std::expected<IOContext, Error>;
    using ExpectChunk = std::expected<Chunk, Error>;
    using ExpectSettings = std::expected<std::vector<std::pair<std::string, std::string>>, Error>;
    using ExpectComment = std::expected<std::optional<std::string>, Error>;
    using ExpectSyncItems = std::expected<std::vector<SyncItem>, Error>;
    using ExpectFileRecords = std::expected<std::vector<FileRecord>, Error>;
    using ExpectActions = std::expected<std::vector<Action>, Error>;

}

