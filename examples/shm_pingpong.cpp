// Round trips between two independent processes over POSIX shared memory.
//
//   pairring_shm_pingpong <name> a [count]    # start first: creates the memory
//   pairring_shm_pingpong <name> b [count]    # in another terminal
//
// Both regions live in one shared memory object: [region of a][region of b].
// Each side reads its own region and writes the other's. There is no
// doorbell: both sides spin, which gives the lowest latency (and burns a core).

#include "pairring/pairring.hpp"
#include "pairring/posix_shm.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr pairring::Config kConfig{64, 4096, 1024};

// Side a creates the object; side b waits until it exists and is sized.
pairring::PosixShm map_shared(const std::string& name, bool create, std::size_t bytes) {
  if (create) {
    pairring::PosixShm::remove(name.c_str());  // a leftover from an earlier run
    return pairring::PosixShm::create(name.c_str(), bytes);
  }
  pairring::PosixShm shm;
  for (int tries = 0; tries < 300; ++tries) {
    shm = pairring::PosixShm::open(name.c_str(), bytes);
    if (shm.valid() || (shm.error() != ENOENT && shm.error() != EINVAL)) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return shm;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3 || (std::string(argv[2]) != "a" && std::string(argv[2]) != "b")) {
    std::cerr << "usage: " << argv[0] << " <name> a|b [count]\n";
    return 2;
  }
  const std::string name = std::string("/") + argv[1];
  const bool is_a = std::string(argv[2]) == "a";
  const std::uint32_t count =
      argc > 3 ? static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 10)) : 100000;

  const std::size_t region = pairring::region_size(kConfig);
  const pairring::PosixShm shm = map_shared(name, is_a, 2 * region);
  if (!shm.valid()) {
    std::cerr << "cannot map shared memory " << name << ": " << std::strerror(shm.error()) << "\n";
    return 1;
  }
  auto* base = static_cast<unsigned char*>(shm.data());
  unsigned char* mine = is_a ? base : base + region;
  unsigned char* theirs = is_a ? base + region : base;

  pairring::MappedRemoteRegion remote(theirs, region);
  pairring::Channel ch({mine, region}, remote, kConfig);
  while (ch.poll() != pairring::State::kEstablished) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::cout << "established\n";

  std::vector<double> rtt_us;
  rtt_us.reserve(count);
  std::uint32_t got = 0;
  if (is_a) {
    for (std::uint32_t i = 0; i < count; ++i) {
      const auto t0 = std::chrono::steady_clock::now();
      while (!ch.send(&i, sizeof(i))) {
      }
      while (ch.drain([&](const void*, std::size_t) { ++got; }) == 0) {
      }
      rtt_us.push_back(
          std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
    }
  } else {
    // Count messages, not drain() calls: one drain() delivers everything pending.
    while (got < count) {
      ch.drain([&](const void* p, std::size_t n) {
        while (!ch.send(p, n)) {
        }
        ++got;
      });
    }
  }

  if (is_a) {
    std::sort(rtt_us.begin(), rtt_us.end());
    std::cout << "round trip (us): min " << rtt_us.front() << "  p50 " << rtt_us[rtt_us.size() / 2]
              << "  p99 " << rtt_us[rtt_us.size() * 99 / 100] << "\n";
    pairring::PosixShm::remove(name.c_str());
  }
  return got == count ? 0 : 1;
}
