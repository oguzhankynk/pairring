# Integrating pairring into a product

This page describes how to split repositories and CMake targets when pairring
carries messages in a real product, with a layer below that pairring does not
ship.

## What pairring ships

| Target | Contents |
|---|---|
| `pairring::core` | `Channel`, `Config`, `RemoteRegion` (the lower layer contract), `MappedRemoteRegion`. No platform code. |
| `pairring::posix_shm` | Optional (`PAIRRING_WITH_POSIX_SHM`). `PosixShm`: a named POSIX shared memory object that holds both regions, for two processes on one host. Useful as the reference backend and for tests. |

Every other backend lives outside this repository. pairring does not know about
any transport, and nothing in `pairring::core` changes when a backend is added.

## Layers and who owns them

```
 application code         uses Channel: send(), drain(), receive()
 ───────────────────────────────────────────────────────────────
 pairring::core            channel, handshake, rings      (this repository)
 ───────────────────────────────────────────────────────────────
 backend                   implements RemoteRegion        (pairring::posix_shm,
                                                           or your own repository)
```

The dependency points one way: a backend depends on `pairring::core`, and
`pairring::core` never depends on a backend.

## Example: an RDMA backend

Suppose a product moves messages between two hosts over RDMA, using the verbs
API from rdma-core. pairring does not ship RDMA support, so the integrator
writes a backend in a repository of their own. The names below are
illustrative.

```
pairring                (this repository)   pairring::core, pairring::posix_shm
    ▲
pairring-rdma           (integrator)        example::pairring_rdma
    ▲
app                     (integrator)        the product; fetches both
```

The backend maps the `RemoteRegion` operations onto verbs. For example,
`write()` becomes an RDMA WRITE into the peer's registered region, and
`notify()` becomes a WRITE WITH IMMEDIATE that completes on the peer's receive
queue. Whether a given device and its configuration meet the contract in
[`region.hpp`](../include/pairring/region.hpp) is for the backend author to
check. The ordering and atomicity of `store64()` need the most care. Soft-RoCE
(`rxe`) lets the backend be developed and tested without RDMA hardware.

### The backend repository

```cmake
# pairring-rdma/CMakeLists.txt
cmake_minimum_required(VERSION 3.25)
project(pairring_rdma LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(pairring
  GIT_REPOSITORY https://github.com/oguzhankynk/pairring.git
  GIT_TAG        <commit>            # used only when this repository builds alone
  FIND_PACKAGE_ARGS 0.2)             # an installed pairring is used if present
FetchContent_MakeAvailable(pairring)

find_package(PkgConfig REQUIRED)
pkg_check_modules(IBVERBS REQUIRED IMPORTED_TARGET libibverbs)

add_library(pairring_rdma src/rdma_region.cpp)
add_library(example::pairring_rdma ALIAS pairring_rdma)
target_include_directories(pairring_rdma PUBLIC include)
target_link_libraries(pairring_rdma
  PUBLIC  pairring::core             # RemoteRegion is part of this library's API
  PRIVATE PkgConfig::IBVERBS)        # verbs stay an implementation detail
```

Keep the transport's types out of the public header. Expose a factory that
returns the pairring interface:

```cpp
// pairring-rdma/include/example/pairring_rdma.hpp
#include <pairring/region.hpp>
#include <memory>
#include <string>

namespace example {

struct RdmaParams {
  std::string device;     // e.g. "mlx5_0" or "rxe0"
  std::string peer;       // address of the other endpoint
  std::size_t size = 0;   // region size: pairring::region_size(config)
};

struct RdmaEndpoint {
  pairring::LocalRegion local;                     // memory this side reads
  std::unique_ptr<pairring::RemoteRegion> remote;  // writes into the peer
};

RdmaEndpoint connect_rdma(const RdmaParams& params);

}  // namespace example
```

Because `libibverbs` is a `PRIVATE` dependency and its headers appear only in
`src/`, code that includes `pairring_rdma.hpp` does not see `<infiniband/verbs.h>`.

### The product repository

The product declares every dependency in one file, and declares pairring
**before** the backend:

```cmake
# app/cmake/deps.cmake
include(FetchContent)

FetchContent_Declare(pairring
  GIT_REPOSITORY https://github.com/oguzhankynk/pairring.git
  GIT_TAG        <commit>)
set(PAIRRING_WITH_POSIX_SHM ON)      # used by the tests below

FetchContent_Declare(pairring_rdma
  GIT_REPOSITORY https://git.example.com/pairring-rdma.git
  GIT_TAG        <commit>)

FetchContent_MakeAvailable(pairring pairring_rdma)
```

With FetchContent, the first declaration of a name wins. Since the product
declares `pairring` first, the backend's own `FetchContent_Declare(pairring ...)`
is ignored, and the whole build uses one pairring version. Without that
declaration, the first backend added would silently choose the version for
everyone.

Pin by commit, not by branch. Only the top-level project pins exact versions.
A backend asks only for a minimum (`FIND_PACKAGE_ARGS 0.2`).

### Only the entry point knows the backend

Inside the product, the message-handling code links only `pairring::core`. Only
the executable that creates the regions links a backend:

```cmake
add_library(app_logic src/logic.cpp)                  # takes a pairring::Channel&
target_link_libraries(app_logic PUBLIC pairring::core)

add_executable(app src/main.cpp)                      # connect_rdma(), then run
target_link_libraries(app PRIVATE app_logic example::pairring_rdma)

add_executable(app_test tests/logic_test.cpp)         # same logic over shared memory
target_link_libraries(app_test PRIVATE app_logic pairring::posix_shm)
```

The same logic is tested on any Linux machine over shared memory and runs over
RDMA in production. If another component of the product needs a different
backend, or a different protocol on top of pairring, it links its own targets,
and nothing from one component appears in the other's include paths. To keep it
that way, use `target_include_directories()` and `target_compile_definitions()`,
never the directory-wide `include_directories()` or `add_definitions()`.

## Versions

Two numbers matter, and they are separate:

- **Library version** (`pairring_VERSION`, semantic versioning). It is checked by
  `find_package(pairring 0.2)` and governs the API.
- **Protocol version**. It is carried in the handshake. Two endpoints built from
  different library versions can talk if their protocol versions match. If they
  do not, the channel reports `kIncompatible` instead of misreading data.

When two programs that talk to each other live in separate repositories and pin
pairring separately, test that pair against each other in CI.

## Alternatives to FetchContent

- **A package manager** (vcpkg overlay ports, a Conan remote). Install pairring
  and each backend as packages, and use `find_package()` everywhere. This scales
  best when many products share the same backends.
- **Git submodules**. They work, but when two dependencies carry their own copy
  of pairring, the duplicates must be removed by hand.
