# pairring

**A point-to-point message channel over memory you can write remotely.**

pairring connects two endpoints with a pair of rings: each direction is a ring
in the receiver's memory that only the sender writes. It sits between a layer
that moves bytes into remote memory (shared memory, a device window, RDMA, a
middleware of your own) and whatever produces your messages (any serializer).
It knows neither: the layer below is a five-function interface, and messages
are plain byte strings.

- Header-only C++17. No heap and no exceptions after construction, no threads,
  and no channel operation except `wait_notify()` blocks.
- Variable-size ("pipe") or fixed-size ("slot") records: one ring design, one
  geometry setting.
- Every record carries a CRC-32C; corrupt records never reach the application.
- Handshake with epochs: either side can restart and reconnect; stale data
  from an earlier session is never read.
- Doorbells are hints: one wakeup delivers everything that arrived, however
  many doorbells stand behind it.

```
   endpoint A                                   endpoint B
 ┌──────────────────────────┐                 ┌──────────────────────────┐
 │ A's region (A reads)     │                 │ B's region (B reads)     │
 │  rx ring  ◄──── B writes │                 │  rx ring  ◄──── A writes │
 │  rx_tail  ◄──── B        │   send()        │  rx_tail  ◄──── A        │
 │  tx_head  ◄──── B        │ ──────────────► │  tx_head  ◄──── A        │
 └──────────────────────────┘   drain()       └──────────────────────────┘
```

No endpoint ever reads the other's memory: each reads only its own region.

## Quick example

```cpp
#include <pairring/pairring.hpp>

// `mine`: this endpoint's region; `theirs`: the peer's region, mapped here.
pairring::Config cfg;                                  // 64 B granules, 1 MiB ring
pairring::MappedRemoteRegion remote(theirs, size, ring_doorbell, &bell);
pairring::Channel ch({mine, size}, remote, cfg);

while (ch.poll() != pairring::State::kEstablished) {
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

ch.send(msg, len);                                     // all or nothing; false if full
ch.drain([](const void* payload, std::size_t len) {    // zero-copy, every pending message
  handle(payload, len);
});
```

An application-owned receive thread can use a native/transport wait before draining:

```cpp
for (;;) {
  ch.wait_notify();  // native binding, or core polling fallback
  ch.drain(handle);
}
```

`wait_notify()` has no message-count result. Native backends may bind their
blocking wait mechanism to the channel; without a binding, core waits until
`rx_tail` has advanced past consumed data.

Handshake should not rely on `wait_notify()` alone: a peer may not be awake,
and a backend may not provide timeout wakeups. Use an application retry interval:

```cpp
while (ch.poll() != pairring::State::kEstablished) {
  std::this_thread::sleep_for(retry_interval);
}
```

The first `poll()` publishes the endpoint's announcement. Subsequent polls
advance the handshake and may retransmit it according to core's retry policy.
`poll()` never blocks.

`examples/shm_pingpong.cpp` runs two processes over POSIX shared memory.

## CMake targets

| Target | Contents |
|---|---|
| `pairring::core` | Everything above: `Channel`, `Config`, `RemoteRegion`, `MappedRemoteRegion`. No platform code. |
| `pairring::posix_shm` | Optional: `PosixShm`, a named POSIX shared memory object for two processes on one host. Header `<pairring/posix_shm.hpp>`. |

```cmake
find_package(pairring 0.2 REQUIRED COMPONENTS posix_shm)   # or FetchContent
target_link_libraries(my_app PRIVATE pairring::posix_shm)  # brings pairring::core
```

`PAIRRING_WITH_POSIX_SHM` builds the component; it is on by default only when
pairring is the top-level project, so a parent project sets it before adding
pairring.

## Plugging in the layer below

Implement `pairring::RemoteRegion`; give the channel your local region as a
pointer and a size.

| Function | Required | Contract |
|---|---|---|
| `write(off, src, len)` | yes | Bulk copy into the peer's region. No atomicity, no ordering. |
| `writev(off, pieces, n)` | no | Pieces back to back. Default: one `write` per piece. |
| `store64(off, v)` | yes | 8-aligned, single-copy atomic, release: earlier operations visible no later than `v`. |
| `notify()` | yes | Doorbell, after earlier operations. Sticky: not lost if the peer is not waiting. |
| `size()` | yes | Size of the peer's region. |

When the peer's region is mapped into your process, `MappedRemoteRegion` is
ready to use; you only supply the doorbell (an eventfd, a futex, an interrupt),
or nothing, and let the peer poll.

Creating and connecting regions stays with the layer below. A local region
needs `pairring::region_size(config)` bytes.

## Using pairring in a product

pairring ships `pairring::core` and, optionally, a POSIX shared memory backend
(`pairring::posix_shm`). Any other backend (RDMA, a device window, a middleware
of your own) lives in your own repository, depends on `pairring::core`, and
keeps its transport's headers private. The product pins one pairring version
for the whole build. Only the executable that creates the regions links the
backend, while the message-handling code links `pairring::core` alone and can
be tested over shared memory.

[`docs/integration.md`](docs/integration.md) walks through this with an RDMA
backend: repository layout, CMake for the backend and the product, and
versioning.

## Feeding a serializer

Messages are byte strings, so anything that encodes into a buffer and decodes
from one fits:

- `send(buf, len)` returns `true` or `false`, never a partial message.
- `drain(fn)` hands every pending message to `fn` in place, without copying.
- `receive(buf, cap)` copies one message out; `next_size()` tells its length first.

A transport-style adapter is a few lines: `send` maps to `send`, `receive` to `receive`.

## Configuration

```cpp
struct Config {
  std::uint32_t granule_size  = 64;     // power of two, >= 16
  std::uint32_t granule_count = 16384;  // power of two, >= 2
  std::uint32_t max_message   = 4096;   // must fit in half the ring
};
```

- **Pipe behavior**: small granules; a message takes as many as it needs.
- **Slot behavior**: `granule_size >= 8 + max_message`; one message per granule.
  A corrupt message is then dropped and the session continues; with
  multi-granule records it ends the session, because a corrupt length hides
  where the next record starts.

Each endpoint configures the ring it receives on; the two directions may differ.

## Sessions

`poll()` (also called by `drain()` and `receive()`) runs the handshake. A
channel is `kHandshaking`, `kEstablished`, `kBroken` (the layer below failed or
the ring was corrupt) or `kIncompatible` (another protocol version). `restart()`
begins a new session; a peer that restarts is detected by its new epoch.
Within a session messages arrive once and in order; messages in flight when a
session ends are dropped.

The full protocol, byte for byte: [`docs/protocol.md`](docs/protocol.md).

## Threads

One thread may call `send()` while another receives (`poll`, `drain`,
`receive`, `next_size`, `restart`). A single thread may do both, and may call
`send()` from inside a `drain()` callback.

## Building and testing

```bash
cmake --preset debug && cmake --build --preset debug && ctest --preset debug
```

Other presets: `release`, `asan`, `tsan`, `coverage`, `tidy`, `cppcheck`.
`scripts/run_checks.sh` runs every quality gate in CI order. Enable the
pre-commit format check with `git config core.hooksPath .githooks`.

Because the library is header-only, `src/header_check.cpp` and
`posix_shm/header_check.cpp` compile every public header on its own so that
the warnings and static analyzers cover them.

Requirements: a little-endian target, a C++17 compiler (GCC 11+ / Clang 14+),
CMake 3.25+. The tests and the example use Linux (POSIX shared memory,
eventfd). Tests fetch GoogleTest via `FetchContent`.

## Layout

```
include/pairring/
  pairring.hpp        everything
  region.hpp          RemoteRegion, LocalRegion: the lower layer contract
  config.hpp          Config, region_size(), layout
  channel.hpp         Channel, State, Stats
  mapped_region.hpp   MappedRemoteRegion
  crc32c.hpp          CRC-32C
posix_shm/include/pairring/
  posix_shm.hpp       PosixShm (target pairring::posix_shm)
docs/protocol.md      the protocol
docs/integration.md   repositories and CMake in a product
src/                  generated version header, header self-check
tests/unit/           unit, protocol, thread and two-process tests
examples/             shm_pingpong
```

## License

MIT, see `LICENSE`.
