#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "structs.h"

namespace jsync_ns
{
    // Largest command body (the bytes after the 15 byte header) either side
    // will send or accept.
    constexpr size_t MAX_COMMAND_LEN = 64 * 1024;

    // Terminates every field on the wire (DLE, 0x10). It is a control
    // character, so it can't appear in a file name.
    constexpr char FIELD_SEP = '\x10';

    // Converts to the wire format described in Commands.md:
    // "JS1.0<FS><8 digit length><FS>cmd=...<FS>key=value<FS>...". out is
    // replaced. An error is returned if a value can't be represented (e.g.
    // contains FIELD_SEP).

    // Separates the regexes inside the excludes value of REQ-SCAN. FIELD_SEP
    // can't be used (it ends a field) and regexes may contain ',' or '|'.
    constexpr char EXCLUDE_SEP = '\x1f';

    // Builds a REQ-SCAN: cmd=REQ-SCAN<FS>directory=<d><FS>excludes=<r1><US><r2>...;
    // The excludes key is omitted when the list is empty.
    ExpectBool convertToWire(const ScanRequest&, std::vector<uint8_t>& out);

    // Builds a DATA-SCAN entry (one per file, status=continue).
    ExpectBool convertToWire(const ScanInfo&, std::vector<uint8_t>& out);

    // Builds a REQ-READ: directory and file, both mandatory.
    ExpectBool convertToWire(const ReadRequest&, std::vector<uint8_t>& out);

    // Builds an RSP-WRITE: status=complete or status=fail with text if non-empty.
    ExpectBool convertToWire(const WriteResponse&, std::vector<uint8_t>& out);

    // Builds a DATA-CHUNK: the message followed immediately by the chunk's
    // chunk_size bytes. status=complete on the last chunk, otherwise continue.
    ExpectBool convertToWire(const Chunk&, std::vector<uint8_t>& out);

    // Builds a REQ-WRITE: directory, file, hash, total_size, mtime and permission,
    // all mandatory.
    ExpectBool convertToWire(const WriteRequest&, std::vector<uint8_t>& out);

    // Builds an RSP-READ: status=complete with hash, mtime and permission, or
    // status=fail with text if non-empty.
    ExpectBool convertToWire(const ReadResponse&, std::vector<uint8_t>& out);

    // Builds a REQ-META: directory and file, both mandatory.
    ExpectBool convertToWire(const MetaRequest&, std::vector<uint8_t>& out);

    // Builds an RSP-META: status=complete with hash, mtime, permission and size,
    // or status=fail with text if non-empty.
    ExpectBool convertToWire(const MetaResponse&, std::vector<uint8_t>& out);

    // Builds the final RSP-SCAN (status=complete|fail, text if non-empty).
    ExpectBool convertToWire(const ScanResponse&, std::vector<uint8_t>& out);

    // The inverse of convertToWire: fill a struct from the key/value pairs that
    // read_command returns. Each returns an EPROTO error if a mandatory key is
    // missing or a value is malformed; the struct is only modified on success.
    using KeyValues = std::map<std::string, std::string>;

    // REQ-SCAN: directory mandatory, excludes optional (split on EXCLUDE_SEP).
    ExpectBool convertFromWire(const KeyValues&, ScanRequest&);

    // DATA-SCAN: file, size, mtime, permission. info.directory is not on the
    // wire and is left untouched.
    ExpectBool convertFromWire(const KeyValues&, ScanInfo&);

    // RSP-SCAN: status=complete|fail, text optional.
    ExpectBool convertFromWire(const KeyValues&, ScanResponse&);

    // REQ-READ: directory, file.
    ExpectBool convertFromWire(const KeyValues&, ReadRequest&);

    // RSP-WRITE: directory, file, status=complete|fail, text optional.
    ExpectBool convertFromWire(const KeyValues&, WriteResponse&);

    // DATA-CHUNK: data is the chunk bytes read_command collected; its size must
    // equal chunk_size. status=continue|complete sets Chunk::last.
    ExpectBool convertFromWire(const KeyValues&, const std::vector<uint8_t>& data, Chunk&);

    // REQ-WRITE: directory, file, hash (40 lowercase hex), total_size, mtime, permission.
    ExpectBool convertFromWire(const KeyValues&, WriteRequest&);

    // RSP-READ: directory, file, status; hash, mtime, permission also when complete.
    ExpectBool convertFromWire(const KeyValues&, ReadResponse&);

    // REQ-META: directory, file.
    ExpectBool convertFromWire(const KeyValues&, MetaRequest&);

    // RSP-META: directory, file, status; hash, mtime, permission, size also when
    // complete; text optional.
    ExpectBool convertFromWire(const KeyValues&, MetaResponse&);
}
