# Networking (`std/net`)

`std/net` provides non-blocking IPv4 and IPv6 networking integrated with Tulia's coroutine runtime. Coroutines waiting in `accept`, `connect`, `read`, `write`, `recv`, or `send` yield their worker thread to other coroutines and respond promptly to cancellation and deadlines.

All socket types (`TcpListener`, `TcpStream`, `TcpReader`, `TcpWriter`, `UdpSocket`) are marked `@[coroutines(any)]`, close their underlying descriptor on `drop`, and support idempotent `close()`. Operations after `close()` return `Err(io.IoError.NotConnected)`.

DNS resolution and `connect_to(host, port)` are planned for a later phase; `std/net` operates on numeric `SocketAddr` values.

## Socket Addresses (`SocketAddr`)

`SocketAddr` is a copyable enum (`V4([4]u8, u16)` or `V6([16]u8, u16, u32)`) implementing `core.FromStr`, `Display`, `Eq`, and `Hash`:

- Parsing accepts `"a.b.c.d:port"` (rejecting leading zeros in IPv4 octets) and `"[ipv6]:port"` with optional numeric `%scope` per RFC 4291 §2.2. Malformed syntax returns `core.ParseError.InvalidFormat`; out-of-range octets or ports return `core.ParseError.OutOfRange`.
- Formatting follows RFC 5952 (lowercase hex, longest zero run of length ≥ 2 compressed to `::`, leftmost winning ties, IPv4-mapped addresses as `::ffff:a.b.c.d`).

```tulia
import "std/net";

fun main() {
    const v4 = net.SocketAddr.from_str("127.0.0.1:8080").expect("valid v4");
    const v6 = net.SocketAddr.from_str("[2001:0db8:0:0:0:0:0:1]:443").expect("valid v6");
    assert(f"{v4}" as str == "127.0.0.1:8080");
    assert(f"{v6}" as str == "[2001:db8::1]:443");
    assert(v6.port() == 443);
}
```

## TCP (`TcpListener`, `TcpStream`, `split`)

- `TcpListener.bind(addr, backlog: 1024)` sets `SO_REUSEADDR` (and `IPV6_V6ONLY` on IPv6), binds, and listens. `accept()` returns `(TcpStream, SocketAddr)`.
- `TcpStream.connect(addr, timeout: time.seconds(30))` connects non-blockingly and enables `TCP_NODELAY` by default (`set_no_delay(bool)` changes it).
- `TcpStream` implements `io.Reader`, `io.Writer`, and `io.Closer`. Use `io.write_fully(stream.&mut, data)` to write an entire slice.
- `set_read_deadline(Option![time.Instant])` and `set_write_deadline(Option![time.Instant])` bound subsequent reads or writes with `Err(io.IoError.TimedOut)`; after a timeout, the stream remains usable and unread bytes are preserved.
- `(move stream).split()` splits a `TcpStream` into independent `(TcpReader, TcpWriter)` halves for full-duplex use across two coroutines. Dropping `TcpWriter` sends a TCP half-close (`shutdown_write`); dropping the last remaining half closes the descriptor.

## Per-Connection Region Pool Pattern

For protocols that handle one request at a time per connection in a single coroutine (such as an echo or line protocol server), keep one `Region` per connection and activate it per request with `region r(from: conn.pool.&mut)`. Each request reuses the same memory slabs without hitting the system allocator, and all temporary allocations are reclaimed when the block ends:

```tulia
import "std/io";
import "std/net";
import "std/process";

struct Conn {
    stream: net.TcpStream;
    pool: Region;
}

fun handle_connection(stream: net.TcpStream) -> Result![(), io.IoError] {
    var conn = Conn.{ stream: move stream, pool: Region() };
    var buf: [256]u8 = [0; 256];
    for {
        const n = conn.stream.read(buf[..])?;
        if n == 0 {
            return Result.Ok(());
        }
        const reply_len = region r(from: conn.pool.&mut) {
            var line = String@(region: r)();
            line.extend(str.from_utf8(buf[0..n]).unwrap_or(""));
            const upper = line.to_ascii_upper();
            io.write_fully(conn.stream.&mut, upper as []u8)?;
            yield upper.len();
        };
        assert(reply_len == n);
    }
}

fun main() -> Result![(), io.IoError] {
    // Servers opening many sockets should raise the soft open-file limit at startup.
    _ = process.raise_open_file_limit();

    var listener = net.TcpListener.bind(net.SocketAddr.loopback_v4(0))?;
    const addr = listener.local_addr()?;

    const srv = cor fun(l: *mut net.TcpListener) -> Result![(), io.IoError] {
        const (s, _peer) = l.accept()?;
        return handle_connection(move s);
    }(listener.&mut);

    var client = net.TcpStream.connect(addr)?;
    io.write_fully(client.&mut, "hello" as []u8)?;
    client.shutdown_write()?;

    var got: [16]u8 = [0; 16];
    const n = client.read(got[..])?;
    assert(str.from_utf8(got[0..n]).expect("utf8") == "HELLO");
    const srv_res = wait srv;
    srv_res?;
    return Result.Ok(());
}
```

Servers that handle many concurrent requests on one connection in separate coroutines (such as HTTP/2 and HTTP/3) instead keep a pool of idle regions and move one region into each request coroutine.

## UDP (`UdpSocket`)

`UdpSocket.bind(addr)` binds an IPv4 or IPv6 datagram socket (`IPV6_V6ONLY` on IPv6):

- Unconnected datagrams: `send_to(buf, addr)`, `recv_from(buf) -> Result![(usize, SocketAddr, bool), io.IoError]`, `recv_from_until(buf, deadline)`. The boolean flag is `true` if the incoming datagram was truncated to fit `buf`.
- Connected datagrams: `connect(addr)` sets a default peer for `send(buf)`, `recv(buf) -> Result![(usize, bool), io.IoError]`, and `recv_until(buf, deadline)`.
- `share()` returns a second handle referencing the same underlying socket so separate coroutines can send and receive concurrently.

## Open-File Limits (`TooManyOpenFiles`)

Every open socket counts against the process's open-file limit (`RLIMIT_NOFILE`, often 1,024 by default). The runtime never changes this limit implicitly. Servers that need more simultaneous connections should call `process.raise_open_file_limit()` at startup (passing `0` raises to the hard limit; passing a specific target raises up to that value without ever lowering the current limit). Note that child processes started afterwards inherit the raised limit, which can affect legacy programs that use POSIX `select()` above 1,024 descriptors.
