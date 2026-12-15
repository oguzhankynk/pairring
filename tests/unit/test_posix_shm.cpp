// pairring::posix_shm: creating, opening and removing named shared memory, and
// a channel between two processes that find each other by name.

#include "pairring/pairring.hpp"
#include "pairring/posix_shm.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <utility>

#include <unistd.h>

#include "test_support.hpp"

#ifdef PAIRRING_COVERAGE
// The child leaves through _exit(), which skips writing coverage data.
extern "C" void __gcov_dump();  // NOLINT(bugprone-reserved-identifier)
#endif

namespace pairring {
namespace {

// A name unique to this process and test; removed when the test ends.
class ScopedName {
public:
  explicit ScopedName(const char* test)
      : name_("/pairring-test-" + std::to_string(::getpid()) + "-" + test) {
    PosixShm::remove(name_.c_str());
  }
  ScopedName(const ScopedName&) = delete;
  ScopedName& operator=(const ScopedName&) = delete;
  ~ScopedName() {
    PosixShm::remove(name_.c_str());
  }
  [[nodiscard]] const char* c_str() const {
    return name_.c_str();
  }

private:
  std::string name_;
};

TEST(PosixShmTest, CreateThenOpenShareTheSameMemory) {
  const ScopedName name("share");
  PosixShm a = PosixShm::create(name.c_str(), 4096);
  ASSERT_TRUE(a.valid()) << std::strerror(a.error());
  EXPECT_EQ(a.error(), 0);
  EXPECT_EQ(a.size(), 4096U);

  const auto* bytes = static_cast<const unsigned char*>(a.data());
  for (std::size_t i = 0; i < a.size(); ++i) {
    ASSERT_EQ(bytes[i], 0U) << "a new object is zero-filled";
  }

  PosixShm b = PosixShm::open(name.c_str(), 4096);
  ASSERT_TRUE(b.valid()) << std::strerror(b.error());
  std::memcpy(a.data(), "hello", 6);
  EXPECT_STREQ(static_cast<const char*>(b.data()), "hello");
}

TEST(PosixShmTest, OpenMapsAPrefix) {
  const ScopedName name("prefix");
  PosixShm a = PosixShm::create(name.c_str(), 8192);
  ASSERT_TRUE(a.valid());
  PosixShm b = PosixShm::open(name.c_str(), 4096);
  ASSERT_TRUE(b.valid());
  EXPECT_EQ(b.size(), 4096U);
}

TEST(PosixShmTest, CreateFailsIfTheNameExists) {
  const ScopedName name("exists");
  PosixShm a = PosixShm::create(name.c_str(), 4096);
  ASSERT_TRUE(a.valid());
  PosixShm b = PosixShm::create(name.c_str(), 4096);
  EXPECT_FALSE(b.valid());
  EXPECT_EQ(b.error(), EEXIST);
  EXPECT_EQ(b.data(), nullptr);
  EXPECT_EQ(b.size(), 0U);
}

TEST(PosixShmTest, OpenFailsWhileTheObjectIsMissingOrTooSmall) {
  const ScopedName name("missing");
  PosixShm missing = PosixShm::open(name.c_str(), 4096);
  EXPECT_FALSE(missing.valid());
  EXPECT_EQ(missing.error(), ENOENT);

  PosixShm a = PosixShm::create(name.c_str(), 4096);
  ASSERT_TRUE(a.valid());
  PosixShm too_big = PosixShm::open(name.c_str(), 8192);
  EXPECT_FALSE(too_big.valid());
  EXPECT_EQ(too_big.error(), EINVAL);
}

TEST(PosixShmTest, ZeroSizeIsRejected) {
  const ScopedName name("zero");
  EXPECT_EQ(PosixShm::create(name.c_str(), 0).error(), EINVAL);
  EXPECT_EQ(PosixShm::open(name.c_str(), 0).error(), EINVAL);
  EXPECT_EQ(PosixShm::open(name.c_str(), 1).error(), ENOENT) << "create(0) left no object";
  EXPECT_EQ(PosixShm::create(nullptr, 4096).error(), EINVAL);
  EXPECT_EQ(PosixShm::open(nullptr, 4096).error(), EINVAL);
  EXPECT_FALSE(PosixShm::remove(nullptr));
}

TEST(PosixShmTest, DefaultIsEmpty) {
  const PosixShm shm;
  EXPECT_FALSE(shm.valid());
  EXPECT_EQ(shm.error(), 0);
  EXPECT_EQ(shm.data(), nullptr);
  EXPECT_EQ(shm.size(), 0U);
}

TEST(PosixShmTest, MoveTransfersTheMapping) {
  const ScopedName name("move");
  PosixShm a = PosixShm::create(name.c_str(), 4096);
  ASSERT_TRUE(a.valid());
  void* const data = a.data();

  PosixShm b(std::move(a));
  EXPECT_FALSE(a.valid());  // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
  EXPECT_EQ(b.data(), data);
  EXPECT_EQ(b.size(), 4096U);

  PosixShm c = PosixShm::create(name.c_str(), 1);  // fails: the name exists
  ASSERT_FALSE(c.valid());
  c = std::move(b);
  EXPECT_FALSE(b.valid());  // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
  EXPECT_EQ(c.data(), data);
  EXPECT_EQ(c.error(), 0);

  PosixShm failed = PosixShm::create(name.c_str(), 1);  // fails: the name exists
  ASSERT_EQ(failed.error(), EEXIST);
  const PosixShm moved(std::move(failed));
  EXPECT_EQ(moved.error(), EEXIST);
  // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
  EXPECT_EQ(failed.error(), 0) << "a moved-from mapping is empty";
}

TEST(PosixShmTest, RemoveKeepsExistingMappings) {
  const ScopedName name("remove");
  PosixShm a = PosixShm::create(name.c_str(), 4096);
  ASSERT_TRUE(a.valid());
  std::memcpy(a.data(), "kept", 5);
  EXPECT_TRUE(PosixShm::remove(name.c_str()));
  EXPECT_FALSE(PosixShm::remove(name.c_str()));
  EXPECT_STREQ(static_cast<const char*>(a.data()), "kept");
  EXPECT_EQ(PosixShm::open(name.c_str(), 1).error(), ENOENT);
}

// Both regions in one object: [parent's region][child's region]. The child
// opens the object by name, as an unrelated process would; both sides poll.
TEST(PosixShmTest, ChannelBetweenTwoProcesses) {
  const ScopedName name("channel");
  const Config cfg{64, 256, 200};
  const std::size_t bytes = region_size(cfg);
  PosixShm shm = PosixShm::create(name.c_str(), 2 * bytes);
  ASSERT_TRUE(shm.valid()) << std::strerror(shm.error());

  constexpr std::uint32_t kCount = 2000;
  const pid_t child = ::fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    shm = PosixShm();  // drop the inherited mapping: use only what open() maps
    PosixShm mine = PosixShm::open(name.c_str(), 2 * bytes);
    std::uint32_t echoed = 0;
    if (mine.valid()) {
      auto* base = static_cast<unsigned char*>(mine.data());
      MappedRemoteRegion to_parent(base, bytes);
      Channel ch({base + bytes, bytes}, to_parent, cfg);
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (echoed < kCount && std::chrono::steady_clock::now() < deadline) {
        ch.drain([&](const void* data, std::size_t n) {
          while (!ch.send(data, n)) {
          }
          ++echoed;
        });
      }
    }
#ifdef PAIRRING_COVERAGE
    __gcov_dump();
#endif
    ::_exit(echoed == kCount ? 0 : 1);
  }

  auto* base = static_cast<unsigned char*>(shm.data());
  MappedRemoteRegion to_child(base + bytes, bytes);
  Channel ch({base, bytes}, to_child, cfg);
  std::uint32_t sent = 0;
  std::uint32_t received = 0;
  bool all_ok = true;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (received < kCount && std::chrono::steady_clock::now() < deadline) {
    while (sent < kCount && sent - received < 4 && ch.poll() == State::kEstablished) {
      const auto m = test::make_message(sent, 1 + sent % cfg.max_message);
      if (!ch.send(m.data(), m.size())) {
        break;
      }
      ++sent;
    }
    ch.drain([&](const void* data, std::size_t n) {
      all_ok =
          all_ok && n == 1 + received % cfg.max_message && test::check_message(data, n, received);
      ++received;
    });
  }
  int status = 0;
  ::waitpid(child, &status, 0);
  EXPECT_EQ(received, kCount);
  EXPECT_TRUE(all_ok);
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

}  // namespace
}  // namespace pairring
