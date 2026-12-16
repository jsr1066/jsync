#include "server.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

#include "file_ops.h"
#include "peer.h"
#include "wire.h"

namespace jsync_ns
{
    namespace
    {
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

    int run_server()
    {
        Peer peer;
        if (!peer.accept())
        {
            return 1;
        }
        return serve(peer);
    }
}
