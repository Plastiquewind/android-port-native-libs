#pragma once
/* Whether a Mali GPU reads DXT textures itself. Some do (a Mali-G52, for example) and most do not. Vulkan cannot tell:
 * PanVK builds for Android report DXT formats either way and decode them where the GPU cannot. The kernel driver
 * knows, from the GPU's register of compressed formats. */
#include <cstdint>
#include <cstring>
#if defined(__ANDROID__)
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>
#endif

namespace dxvk {

  struct MaliFormats {
    enum Answer { Unknown, Yes, No };

    /* The kernel driver's properties: a 32-bit header (number << 2 | log2 of the value's size), then the value.
     * Property 9 is the first word of the format register; its bits 7 to 9 stand for DXT1, DXT3 and DXT5. */
    static Answer dxt(const uint8_t* data, size_t size) {
      for (size_t at = 0; at + 4 <= size; ) {
        uint32_t header;
        std::memcpy(&header, data + at, 4);
        at += 4;
        const size_t bytes = size_t(1) << (header & 3);
        if (bytes > size - at) break;
        if (header >> 2 == 9) {
          uint64_t value = 0;
          std::memcpy(&value, data + at, bytes);
          return (value >> 7 & 7) == 7 ? Yes : No;
        }
        at += bytes;
      }
      return Unknown;
    }

#if defined(__ANDROID__)
    /* Asks through a context of its own, closed again at once. */
    static Answer dxt() {
      struct Version { uint16_t major, minor; };
      struct Flags { uint32_t create; };
      struct Properties { uint64_t buffer; uint32_t size, flags; };

      const int fd = ::open("/dev/mali0", O_RDWR | O_CLOEXEC);
      if (fd < 0) return Unknown;
      Answer answer = Unknown;
      // Number 52 greets the kernel driver of GPUs with command streams and has to come first; 0 is for the others.
      Version version = { 1, 21 };
      bool open = !::ioctl(fd, _IOWR(0x80, 52, Version), &version);
      if (!open) {
        version = { 11, 31 };
        open = !::ioctl(fd, _IOWR(0x80, 0, Version), &version);
      }
      Flags flags = { 0 };
      if (open && !::ioctl(fd, _IOW(0x80, 1, Flags), &flags)) {
        Properties request = { };
        const int size = ::ioctl(fd, _IOW(0x80, 3, Properties), &request);   // without a buffer: the size
        if (size > 0 && size < 65536) {
          std::vector<uint8_t> data(size);
          request.buffer = uint64_t(reinterpret_cast<uintptr_t>(data.data()));
          request.size = uint32_t(size);
          if (::ioctl(fd, _IOW(0x80, 3, Properties), &request) > 0)
            answer = dxt(data.data(), data.size());
        }
      }
      ::close(fd);
      return answer;
    }
#else
    static Answer dxt() { return Unknown; }
#endif
  };

}
