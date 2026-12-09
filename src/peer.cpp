#include "peer.h"
#include "file_ops.h"
#include "wire.h"

#include <cerrno>
#include <cstdlib>
#include <chrono>
#include <csignal>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

extern char** environ;

namespace jsync_ns
{
    namespace
    {
        // Each side sends this first and skips anything before it from the
        // other side (e.g. shell startup noise). Also serves as a version check.
        constexpr char MAGIC[] = "JSYNC1\n";
        constexpr size_t MAGIC_LEN = sizeof(MAGIC) - 1;
        constexpr size_t MAX_NOISE = 64 * 1024;

        // ~/.local/state/jsync/jsync.log; spdlog creates missing directories.
        std::string server_log_path()
        {
            const char* home = std::getenv("HOME");
            if (home == nullptr || *home == '\0')
            {
                return {};
            }
            return std::string(home) + "/.local/state/jsync/jsync.log";
        }

        // Logs the error for the named command and wraps it for return.
        std::unexpected<Error> fail(const char* command, std::string message, int code)
        {
            spdlog::error("{}: {} (code {})", command, message, code);
            return std::unexpected(Error{std::move(message), code, ErrorKind::Errno});
        }

        std::unexpected<Error> fail_errno(const char* command, const char* what, int code)
        {
            return fail(command, std::string(what) + ": " + std::strerror(code), code);
        }

        // A dead remote should surface as EPIPE from write(), not kill us.
        void ignore_sigpipe()
        {
            static std::once_flag once;
            std::call_once(once, [] { std::signal(SIGPIPE, SIG_IGN); });
        }

        bool make_pipe(int fds[2])
        {
            if (::pipe(fds) != 0) return false;
            for (int i = 0; i < 2; ++i)
            {
                int flags = ::fcntl(fds[i], F_GETFD);
                ::fcntl(fds[i], F_SETFD, flags | FD_CLOEXEC);
            }
            return true;
        }

        void close_fd(int& fd)
        {
            if (fd >= 0)
            {
                ::close(fd);
                fd = -1;
            }
        }

        // Error text goes into a field of a wire message, so it can't hold the delimiters.
        std::string flatten(std::string text)
        {
            for (char& c : text)
            {
                if (c == '\n' || c == FIELD_SEP)
                {
                    c = ' ';
                }
            }
            return text;
        }

        std::string describe_status(int status)
        {
            if (WIFEXITED(status)) return "exited with status " + std::to_string(WEXITSTATUS(status));
            if (WIFSIGNALED(status)) return "killed by signal " + std::to_string(WTERMSIG(status));
            return "ended";
        }
    }

    Peer::Peer()
    {
        ignore_sigpipe();
    }

    Peer::~Peer()
    {
        close();
    }

    ExpectBool Peer::connect(const std::string& host)
    {
        return spawn({"ssh", "-T", host, "jsync", "--server"});
    }

    ExpectBool Peer::accept()
    {
        // stdout is the protocol stream, so log to a file instead, falling
        // back to stderr if the file can't be opened (e.g. no write access).
        const std::string log_path = server_log_path();
        std::string log_error;
        try
        {
            if (log_path.empty())
            {
                throw spdlog::spdlog_ex("HOME is not set");
            }
            spdlog::set_default_logger(spdlog::basic_logger_mt("jsync", log_path));
        }
        catch (const spdlog::spdlog_ex& ex)
        {
            log_error = ex.what();
            spdlog::set_default_logger(spdlog::stderr_color_mt("jsync"));
        }
        if (!log_error.empty())
        {
            spdlog::warn("cannot log to {}, using stderr: {}", log_path, log_error);
        }
        return attach(STDIN_FILENO, STDOUT_FILENO, false);
    }

    ExpectBool Peer::spawn(const std::vector<std::string>& argv)
    {
        if (is_connected())
        {
            return fail("spawn", "already connected", EISCONN);
        }
        if (argv.empty())
        {
            return fail("spawn", "empty command", EINVAL);
        }

        int to_child[2];
        int from_child[2];
        if (!make_pipe(to_child))
        {
            return fail_errno("spawn", "pipe", errno);
        }
        if (!make_pipe(from_child))
        {
            int err = errno;
            ::close(to_child[0]);
            ::close(to_child[1]);
            return fail_errno("spawn", "pipe", err);
        }

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        // The pipe ends are close-on-exec; dup2 onto 0/1 clears that for the child's copies.
        posix_spawn_file_actions_adddup2(&actions, to_child[0], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&actions, from_child[1], STDOUT_FILENO);

        std::vector<char*> args;
        for (const auto& a : argv)
        {
            args.push_back(const_cast<char*>(a.c_str()));
        }
        args.push_back(nullptr);

        pid_t pid;
        int rc = posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), environ);
        posix_spawn_file_actions_destroy(&actions);

        ::close(to_child[0]);
        ::close(from_child[1]);
        if (rc != 0)
        {
            ::close(to_child[1]);
            ::close(from_child[0]);
            return fail_errno("spawn", argv[0].c_str(), rc);
        }

        spdlog::info("spawned {} (pid {})", argv[0], static_cast<int>(pid));
        child_ = pid;
        read_fd_ = from_child[0];
        write_fd_ = to_child[1];
        owned_ = true;

        auto result = handshake();
        if (!result)
        {
            close();
        }
        return result;
    }

    ExpectBool Peer::attach(int read_fd, int write_fd, bool owned)
    {
        if (is_connected())
        {
            return fail("attach", "already connected", EISCONN);
        }
        read_fd_ = read_fd;
        write_fd_ = write_fd;
        owned_ = owned;

        auto result = handshake();
        if (!result)
        {
            close();
        }
        return result;
    }

    ExpectBool Peer::handshake()
    {
        // If the remote is already gone this write fails; the read below then
        // reports the cause (EOF plus the child's exit status).
        send(MAGIC, MAGIC_LEN);

        size_t matched = 0;
        size_t noise = 0;
        while (matched < MAGIC_LEN)
        {
            char c;
            ssize_t n = ::read(read_fd_, &c, 1);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0)
            {
                return fail_errno("handshake", "read", errno);
            }
            if (n == 0)
            {
                // Close our end so a child waiting on stdin can finish.
                close_fd(write_fd_);
                std::string how = reap();
                return fail("handshake",
                            "remote closed the connection" + (how.empty() ? "" : " (" + how + ")"),
                            ECONNRESET);
            }
            if (c == MAGIC[matched])
            {
                ++matched;
            }
            else
            {
                noise += matched + 1;
                // MAGIC has no repeated prefix, so only 'J' can restart a match.
                matched = (c == MAGIC[0]) ? 1 : 0;
                if (noise > MAX_NOISE)
                {
                    return fail("handshake", "no jsync handshake from remote", EPROTO);
                }
            }
        }
        if (noise > 0)
        {
            spdlog::warn("skipped {} bytes of noise before handshake", noise);
        }
        spdlog::info("handshake complete");
        return true;
    }

    ExpectBool Peer::send(const void* buf, size_t n)
    {
        const char* p = static_cast<const char*>(buf);
        while (n > 0)
        {
            ssize_t w = ::write(write_fd_, p, n);
            if (w < 0)
            {
                if (errno == EINTR) continue;
                return fail_errno("send", "write", errno);
            }
            p += w;
            n -= static_cast<size_t>(w);
        }
        return true;
    }

    ExpectBool Peer::receive(void* buf, size_t n)
    {
        char* p = static_cast<char*>(buf);
        while (n > 0)
        {
            ssize_t r = ::read(read_fd_, p, n);
            if (r < 0)
            {
                if (errno == EINTR) continue;
                return fail_errno("receive", "read", errno);
            }
            if (r == 0)
            {
                return fail("receive", "connection closed by remote", ECONNRESET);
            }
            p += r;
            n -= static_cast<size_t>(r);
        }
        return true;
    }

    bool Peer::is_connected() const
    {
        return read_fd_ >= 0 && write_fd_ >= 0;
    }

    std::string Peer::reap()
    {
        if (child_ <= 0) return {};

        int status = 0;
        bool killed = false;
        for (int waited_ms = 0;; waited_ms += 10)
        {
            pid_t r = ::waitpid(child_, &status, WNOHANG);
            if (r == child_) break;
            if (r < 0 && errno != EINTR)
            {
                child_ = -1;
                return {};
            }
            if (waited_ms >= 2000 && !killed)
            {
                spdlog::warn("child {} did not exit, killing it", static_cast<int>(child_));
                ::kill(child_, SIGKILL);
                killed = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        child_ = -1;
        return describe_status(status);
    }

    void Peer::close()
    {
        if (owned_)
        {
            close_fd(write_fd_);   // gives the remote EOF
            close_fd(read_fd_);
        }
        else
        {
            write_fd_ = -1;
            read_fd_ = -1;
        }
        owned_ = false;

        std::string how = reap();
        if (!how.empty())
        {
            spdlog::info("child {}", how);
        }
    }

    namespace
    {
        constexpr size_t HEADER_LEN = 15;
    }

    ExpectBool read_command(Peer& peer, std::string& command, std::map<std::string, std::string>& kv, std::vector<uint8_t>& chunk)
    {
        static constexpr char NAME[] = "read_command";
        command.clear();
        kv.clear();
        chunk.clear();

        char hdr[HEADER_LEN];
        if (auto r = peer.receive(hdr, HEADER_LEN); !r)
        {
            return std::unexpected(r.error());
        }
        if (std::memcmp(hdr, "JS1.0", 5) != 0 || hdr[5] != FIELD_SEP || hdr[14] != FIELD_SEP)
        {
            return fail(NAME, "bad header", EPROTO);
        }

        size_t len = 0;
        for (int i = 6; i < 14; ++i)
        {
            if (hdr[i] < '0' || hdr[i] > '9')
            {
                return fail(NAME, "bad length in header", EPROTO);
            }
            len = len * 10 + static_cast<size_t>(hdr[i] - '0');
        }
        if (len > MAX_COMMAND_LEN)
        {
            return fail(NAME, "command too long", EMSGSIZE);
        }

        std::string data(len, '\0');
        if (len > 0)
        {
            if (auto r = peer.receive(data.data(), len); !r)
            {
                return std::unexpected(r.error());
            }
        }

        size_t pos = 0;
        while (pos < data.size())
        {
            size_t end = data.find(FIELD_SEP, pos);
            if (end == std::string::npos)
            {
                end = data.size();
            }
            std::string token = data.substr(pos, end - pos);
            pos = end + 1;
            if (token.empty() || token == "\n")
            {
                continue;
            }
            size_t eq = token.find('=');
            if (eq == std::string::npos || eq == 0)
            {
                return fail(NAME, "malformed key=value: " + token, EPROTO);
            }
            kv[token.substr(0, eq)] = token.substr(eq + 1);
        }

        auto cmd = kv.find("cmd");
        if (cmd == kv.end())
        {
            return fail(NAME, "missing cmd", EPROTO);
        }
        command = cmd->second;

        auto cs = kv.find("chunk_size");
        if (cs != kv.end())
        {
            const std::string& v = cs->second;
            char* endp = nullptr;
            errno = 0;
            unsigned long long n = std::strtoull(v.c_str(), &endp, 10);
            if (v.empty() || v[0] == '-' || *endp != '\0' || errno != 0)
            {
                return fail(NAME, "bad chunk_size: " + v, EPROTO);
            }
            if (n > MAX_CHUNK)
            {
                return fail(NAME, "chunk_size too large: " + v, EMSGSIZE);
            }
            chunk.resize(n);
            if (n > 0)
            {
                if (auto r = peer.receive(chunk.data(), n); !r)
                {
                    return std::unexpected(r.error());
                }
            }
        }
        return true;
    }

    namespace
    {
        // Removes the temp file of an unfinished write, if one was opened.
        void discard(std::optional<IOContext>& ctx)
        {
            if (ctx && !ctx->temp_path.empty())
            {
                ::unlink(ctx->temp_path.c_str());
            }
        }
    }

    ExpectBool Peer::read_file(const std::string& server_dir, const std::string& local_dir, const std::string& rpath)
    {
        static constexpr char NAME[] = "read_file";
        std::vector<uint8_t> wire;
        if (auto r = convertToWire(ReadRequest{server_dir, rpath}, wire); !r)
        {
            return r;
        }
        if (auto r = send(wire.data(), wire.size()); !r)
        {
            return r;
        }

        FileOps ops;
        std::optional<IOContext> ctx;
        auto chunk = std::make_unique<Chunk>();
        bool done = false;       // the last chunk has been received
        bool short_file = false; // ...but before total_size bytes arrived

        for (;;)
        {
            std::string command;
            std::map<std::string, std::string> kv;
            std::vector<uint8_t> data;
            if (auto r = read_command(*this, command, kv, data); !r)
            {
                discard(ctx);
                return r;
            }

            if (command == "DATA-CHUNK")
            {
                if (done)
                {
                    discard(ctx);
                    return fail(NAME, "data after the end of " + rpath, EPROTO);
                }
                if (auto r = convertFromWire(kv, data, *chunk); !r)
                {
                    discard(ctx);
                    return r;
                }
                if (chunk->rpath != rpath)
                {
                    discard(ctx);
                    return fail(NAME, "received " + chunk->rpath + " while reading " + rpath, EPROTO);
                }
                if (!ctx)
                {
                    // The hash is not known until RSP-READ; it is checked there.
                    auto opened = ops.wopen(local_dir, rpath, chunk->total_size, "", chunk->mtime, chunk->permission);
                    if (!opened)
                    {
                        return std::unexpected(opened.error());
                    }
                    ctx.emplace(std::move(*opened));
                }
                else if (chunk->total_size != ctx->total_size)
                {
                    discard(ctx);
                    return fail(NAME, "total_size of " + rpath + " changed during transfer", EPROTO);
                }

                auto more = ops.write(*ctx, *chunk);
                if (!more)
                {
                    discard(ctx);
                    return more;
                }
                if (!*more && !chunk->last)
                {
                    discard(ctx);
                    return fail(NAME, "more data than total_size for " + rpath, EPROTO);
                }
                // A last chunk before total_size means the file shrank on the
                // server; it then answers RSP-READ status=fail, read below.
                short_file = chunk->last && *more;
                done = chunk->last;
                continue;
            }

            if (command != "RSP-READ")
            {
                discard(ctx);
                return fail(NAME, "unexpected message while reading " + rpath + ": " + command, EPROTO);
            }

            ReadResponse rsp;
            if (auto r = convertFromWire(kv, rsp); !r)
            {
                discard(ctx);
                return r;
            }
            if (!rsp.ok)
            {
                discard(ctx);
                return fail(NAME, "server could not read " + rpath + ": " + rsp.text, EIO);
            }
            if (!done || short_file || rsp.hash != ctx->hash || rsp.mtime != ctx->mtime || rsp.permission != ctx->permission)
            {
                discard(ctx);
                return fail(NAME, "RSP-READ for " + rpath + " does not match the data received", EPROTO);
            }
            auto renamed = ops.rename(local_dir, rpath);
            if (!renamed)
            {
                discard(ctx);
            }
            return renamed;
        }
    }

    ExpectBool Peer::write_file(const std::string& local_dir, const std::string& server_dir, const std::string& rpath)
    {
        static constexpr char NAME[] = "write_file";
        FileOps ops;
        std::string hash;
        if (auto r = ops.hash(local_dir, rpath, hash); !r)
        {
            return r;
        }
        auto ctx = ops.ropen(local_dir, rpath);
        if (!ctx)
        {
            return std::unexpected(ctx.error());
        }

        std::vector<uint8_t> wire;
        WriteRequest req{server_dir, rpath, hash, ctx->total_size, ctx->mtime, ctx->permission};
        if (auto r = convertToWire(req, wire); !r)
        {
            return r;
        }
        if (auto r = send(wire.data(), wire.size()); !r)
        {
            return r;
        }

        auto chunk = std::make_unique<Chunk>();
        for (;;)
        {
            auto more = ops.read(*ctx, *chunk);
            if (!more)
            {
                return more;
            }
            // Every data chunk is sent, and so is the last one even if empty
            // (it carries status=complete): an empty file is a single empty
            // chunk, and a file that shrank ends with an empty last chunk.
            if (chunk->chunk_size > 0 || chunk->last)
            {
                chunk->directory = server_dir;
                if (auto r = convertToWire(*chunk, wire); !r)
                {
                    return r;
                }
                if (auto r = send(wire.data(), wire.size()); !r)
                {
                    return r;
                }
            }
            if (chunk->last)
            {
                break;
            }
        }
        // If the file shrank, the server has still been sent a last chunk, so
        // read its RSP-WRITE (a failure) to keep the stream in step.
        const bool short_file = ctx->bytes_done != ctx->total_size;

        std::string command;
        std::map<std::string, std::string> kv;
        std::vector<uint8_t> data;
        if (auto r = read_command(*this, command, kv, data); !r)
        {
            return r;
        }
        if (command != "RSP-WRITE")
        {
            return fail(NAME, "unexpected response to REQ-WRITE: " + command, EPROTO);
        }
        WriteResponse rsp;
        if (auto r = convertFromWire(kv, rsp); !r)
        {
            return r;
        }
        if (short_file)
        {
            return fail(NAME, rpath + " changed while it was being sent", EIO);
        }
        if (!rsp.ok)
        {
            return fail(NAME, "server could not write " + rpath + ": " + rsp.text, EIO);
        }
        return true;
    }

    ExpectBool Peer::meta_file(const std::string& server_dir, const std::string& rpath, MetaResponse& out)
    {
        static constexpr char NAME[] = "meta_file";
        std::vector<uint8_t> wire;
        if (auto r = convertToWire(MetaRequest{server_dir, rpath}, wire); !r)
        {
            return r;
        }
        if (auto r = send(wire.data(), wire.size()); !r)
        {
            return r;
        }

        std::string command;
        std::map<std::string, std::string> kv;
        std::vector<uint8_t> data;
        if (auto r = read_command(*this, command, kv, data); !r)
        {
            return r;
        }
        if (command != "RSP-META")
        {
            return fail(NAME, "unexpected response to REQ-META: " + command, EPROTO);
        }
        MetaResponse rsp;
        if (auto r = convertFromWire(kv, rsp); !r)
        {
            return r;
        }
        if (rsp.directory != server_dir || rsp.rpath != rpath)
        {
            return fail(NAME, "RSP-META for " + rsp.rpath + " while asking for " + rpath, EPROTO);
        }
        out = std::move(rsp);
        if (out.status != "complete")
        {
            return fail(NAME, "server could not stat " + rpath + ": " + out.text, EIO);
        }
        return true;
    }

    ExpectBool Peer::handle_meta(const std::map<std::string, std::string>& kv)
    {
        MetaResponse rsp;
        MetaRequest req;
        if (auto r = convertFromWire(kv, req); !r)
        {
            // Echo whatever names were sent so the client can match the reply.
            auto dir = kv.find("directory");
            auto file = kv.find("file");
            req.directory = dir == kv.end() ? "" : dir->second;
            req.rpath = file == kv.end() ? "" : file->second;
            rsp.status = "fail";
            rsp.text = flatten(r.error().err);
        }
        else
        {
            FileOps ops;
            if (auto m = ops.meta(req.directory, req.rpath, rsp); !m)
            {
                rsp = MetaResponse{};
                rsp.status = "fail";
                rsp.text = flatten(m.error().err);
            }
        }
        rsp.directory = req.directory;
        rsp.rpath = req.rpath;

        std::vector<uint8_t> wire;
        if (auto r = convertToWire(rsp, wire); !r)
        {
            // e.g. a path that can't go on the wire; report that instead.
            MetaResponse failed;
            failed.status = "fail";
            failed.text = flatten(r.error().err);
            if (auto r2 = convertToWire(failed, wire); !r2)
            {
                return r2;
            }
        }
        return send(wire.data(), wire.size());
    }

    ExpectBool Peer::handle_read(const std::map<std::string, std::string>& kv)
    {
        auto respond_fail = [&](const std::string& directory, const std::string& rpath, const std::string& text) -> ExpectBool
        {
            ReadResponse rsp;
            rsp.directory = directory;
            rsp.rpath = rpath;
            rsp.ok = false;
            rsp.text = flatten(text);
            std::vector<uint8_t> wire;
            if (auto r = convertToWire(rsp, wire); !r)
            {
                return r;
            }
            return send(wire.data(), wire.size());
        };

        ReadRequest req;
        if (auto r = convertFromWire(kv, req); !r)
        {
            return respond_fail("", "", r.error().err);
        }

        FileOps ops;
        auto ctx = ops.ropen(req.directory, req.rpath);
        if (!ctx)
        {
            return respond_fail(req.directory, req.rpath, ctx.error().err);
        }

        auto chunk = std::make_unique<Chunk>();
        std::vector<uint8_t> wire;
        for (;;)
        {
            auto more = ops.read(*ctx, *chunk);
            if (!more)
            {
                return respond_fail(req.directory, req.rpath, more.error().err);
            }
            // See write_file: the last chunk (status=complete) is always sent.
            if (chunk->chunk_size > 0 || chunk->last)
            {
                chunk->directory = req.directory;
                if (auto r = convertToWire(*chunk, wire); !r)
                {
                    return respond_fail(req.directory, req.rpath, r.error().err);
                }
                if (auto r = send(wire.data(), wire.size()); !r)
                {
                    return r;
                }
            }
            if (chunk->last)
            {
                break;
            }
        }
        if (ctx->bytes_done != ctx->total_size)
        {
            return respond_fail(req.directory, req.rpath, req.rpath + " changed while it was being read");
        }

        ReadResponse rsp;
        rsp.directory = req.directory;
        rsp.rpath = req.rpath;
        rsp.hash = ctx->hash;
        rsp.mtime = ctx->mtime;
        rsp.permission = ctx->permission;
        if (auto r = convertToWire(rsp, wire); !r)
        {
            return respond_fail(req.directory, req.rpath, r.error().err);
        }
        return send(wire.data(), wire.size());
    }

    ExpectBool Peer::handle_write(const std::map<std::string, std::string>& kv)
    {
        static constexpr char NAME[] = "handle_write";
        std::vector<uint8_t> wire;
        auto respond = [&](const std::string& directory, const std::string& rpath, const std::string& error) -> ExpectBool
        {
            WriteResponse rsp;
            rsp.directory = directory;
            rsp.rpath = rpath;
            rsp.ok = error.empty();
            rsp.text = flatten(error);
            if (auto r = convertToWire(rsp, wire); !r)
            {
                return r;
            }
            return send(wire.data(), wire.size());
        };

        WriteRequest req;
        if (auto r = convertFromWire(kv, req); !r)
        {
            // How much data follows is unknown, so the stream can't be resynchronized.
            auto dir = kv.find("directory");
            auto file = kv.find("file");
            respond(dir == kv.end() ? "" : dir->second, file == kv.end() ? "" : file->second, r.error().err);
            return r;
        }

        FileOps ops;
        std::string error; // set once the write has failed; the chunks are then just consumed
        std::optional<IOContext> ctx;
        if (auto opened = ops.wopen(req.directory, req.rpath, req.total_size, req.hash, req.mtime, req.permission); opened)
        {
            ctx.emplace(std::move(*opened));
        }
        else
        {
            error = opened.error().err;
        }

        auto chunk = std::make_unique<Chunk>();
        size_t received = 0;
        do
        {
            std::string command;
            std::map<std::string, std::string> ckv;
            std::vector<uint8_t> data;
            if (auto r = read_command(*this, command, ckv, data); !r)
            {
                discard(ctx);
                return r;
            }
            if (command != "DATA-CHUNK")
            {
                discard(ctx);
                return fail(NAME, "expected DATA-CHUNK for " + req.rpath + ", got " + command, EPROTO);
            }
            if (auto r = convertFromWire(ckv, data, *chunk); !r)
            {
                discard(ctx);
                return r;
            }
            if (error.empty())
            {
                if (chunk->rpath != req.rpath || chunk->total_size != req.total_size)
                {
                    error = "DATA-CHUNK does not match REQ-WRITE for " + req.rpath;
                }
                else if (auto more = ops.write(*ctx, *chunk); !more)
                {
                    error = more.error().err;
                }
            }
            received += chunk->chunk_size;
            if (received > req.total_size)
            {
                discard(ctx);
                return fail(NAME, "more data than total_size for " + req.rpath, EPROTO);
            }
        } while (!chunk->last);

        if (error.empty() && received != req.total_size)
        {
            error = "short data for " + req.rpath + ": " + std::to_string(received) + " of "
                    + std::to_string(req.total_size) + " bytes";
        }
        if (error.empty())
        {
            if (auto r = ops.rename(req.directory, req.rpath); !r)
            {
                error = r.error().err;
            }
        }
        if (!error.empty())
        {
            discard(ctx);
        }
        return respond(req.directory, req.rpath, error);
    }
}
