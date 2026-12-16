#pragma once

namespace jsync_ns
{
    class Peer;

    // Server loop: answers REQ-SCAN, REQ-META, REQ-READ and REQ-WRITE on peer
    // until the client disconnects (returns 0) or a request fails or the
    // stream breaks (returns 1).
    int serve(Peer& peer);

    // Entry point for "jsync --server", spawned by the client over ssh:
    // accepts the connection on stdin/stdout and runs serve(). Returns the
    // process exit code.
    int run_server();
}
