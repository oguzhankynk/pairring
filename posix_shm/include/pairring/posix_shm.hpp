#ifndef PAIRRING_POSIX_SHM_HPP
#define PAIRRING_POSIX_SHM_HPP

/// @file
/// @brief POSIX shared memory for two endpoints on one host (target pairring::posix_shm).

#include <cerrno>
#include <cstddef>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>

#include <fcntl.h>
#include <unistd.h>

namespace pairring {

/// @brief A mapping of a named POSIX shared memory object.
///
/// One process creates the object with create(), and the other opens it with
/// open(). The object holds whatever layout the two endpoints agree on,
/// typically both local regions back to back. Each endpoint then reads its own
/// region and wraps the other in a MappedRemoteRegion.
///
/// The object is created with mode 0600, so both processes must run as the same
/// user. A new object is zero-filled. Destruction unmaps the memory. The name stays
/// until remove() is called.
class PosixShm {
public:
  /// @brief An empty mapping: valid() is false.
  PosixShm() noexcept = default;

  /// @brief Creates the object `name` with `size` bytes and maps it.
  ///
  /// Fails if the object already exists; call remove() first to replace a
  /// leftover one.
  /// @param name Object name, for example "/my-channel"; not nullptr.
  /// @param size Size in bytes; not 0.
  /// @return The mapping; on failure valid() is false and error() holds errno.
  static PosixShm create(const char* name, std::size_t size) noexcept {
    if (!usable(name, size)) {
      return PosixShm(EINVAL);
    }
    const int fd = ::shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
      return PosixShm(errno);
    }
    if (::ftruncate(fd, static_cast<off_t>(size)) != 0) {
      const int err = errno;
      ::close(fd);
      ::shm_unlink(name);
      return PosixShm(err);
    }
    PosixShm shm = map(fd, size);
    if (!shm.valid()) {
      ::shm_unlink(name);
    }
    return shm;
  }

  /// @brief Opens the existing object `name` and maps its first `size` bytes.
  ///
  /// Fails with ENOENT while the object does not exist and with EINVAL while
  /// it is smaller than `size` (the creator has not sized it yet). A caller
  /// that starts before the creator retries.
  /// @param name Object name, as given to create(); not nullptr.
  /// @param size Bytes to map; not 0.
  /// @return The mapping; on failure valid() is false and error() holds errno.
  static PosixShm open(const char* name, std::size_t size) noexcept {
    if (!usable(name, size)) {
      return PosixShm(EINVAL);
    }
    const int fd = ::shm_open(name, O_RDWR, 0);
    if (fd < 0) {
      return PosixShm(errno);
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
      const int err = errno;
      ::close(fd);
      return PosixShm(err);
    }
    if (st.st_size < 0 || static_cast<std::size_t>(st.st_size) < size) {
      ::close(fd);
      return PosixShm(EINVAL);
    }
    return map(fd, size);
  }

  /// @brief Removes the name `name`. Existing mappings stay valid.
  /// @param name Object name, as given to create().
  /// @return False if it could not be removed (errno says why).
  static bool remove(const char* name) noexcept {
    if (name == nullptr) {
      errno = EINVAL;
      return false;
    }
    return ::shm_unlink(name) == 0;
  }

  PosixShm(const PosixShm&) = delete;
  PosixShm& operator=(const PosixShm&) = delete;

  /// @brief Takes over the mapping of `other`, which becomes empty.
  /// @param other Mapping to take over.
  PosixShm(PosixShm&& other) noexcept
      : data_(other.data_), size_(other.size_), error_(other.error_) {
    other.data_ = nullptr;
    other.size_ = 0;
    other.error_ = 0;
  }

  /// @brief Releases this mapping and takes over the mapping of `other`.
  /// @param other Mapping to take over; it becomes empty.
  /// @return This object.
  PosixShm& operator=(PosixShm&& other) noexcept {
    if (this != &other) {
      release();
      data_ = other.data_;
      size_ = other.size_;
      error_ = other.error_;
      other.data_ = nullptr;
      other.size_ = 0;
      other.error_ = 0;
    }
    return *this;
  }

  /// @brief Unmaps the memory.
  ~PosixShm() {
    release();
  }

  /// @brief Whether the memory is mapped.
  /// @return True if the memory is mapped.
  [[nodiscard]] bool valid() const noexcept {
    return data_ != nullptr;
  }

  /// @brief Why create() or open() failed.
  /// @return Its errno; 0 if it succeeded.
  [[nodiscard]] int error() const noexcept {
    return error_;
  }

  /// @brief Start of the mapping.
  /// @return The page-aligned address; nullptr if not valid().
  [[nodiscard]] void* data() const noexcept {
    return data_;
  }

  /// @brief Size of the mapping.
  /// @return Bytes mapped; 0 if not valid().
  [[nodiscard]] std::size_t size() const noexcept {
    return size_;
  }

private:
  explicit PosixShm(int error) noexcept : error_(error) {}

  static bool usable(const char* name, std::size_t size) noexcept {
    return name != nullptr && size != 0 &&
           size <= static_cast<std::size_t>(std::numeric_limits<off_t>::max());
  }

  static PosixShm map(int fd, std::size_t size) noexcept {
    void* p = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    const int err = errno;
    ::close(fd);
    if (p == MAP_FAILED) {
      return PosixShm(err);
    }
    PosixShm shm;
    shm.data_ = p;
    shm.size_ = size;
    return shm;
  }

  void release() noexcept {
    if (data_ != nullptr) {
      ::munmap(data_, size_);
      data_ = nullptr;
      size_ = 0;
    }
  }

  void* data_ = nullptr;
  std::size_t size_ = 0;
  int error_ = 0;
};

}  // namespace pairring

#endif  // PAIRRING_POSIX_SHM_HPP
