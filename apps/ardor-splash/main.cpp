#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <linux/fb.h>
#include <linux/kd.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace {
constexpr int splashWidth = 1280;
constexpr int splashHeight = 720;
std::vector<std::uint16_t> loadSplash(const char* path)
{
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  if (!input) throw std::runtime_error("splash artwork unavailable");
  const auto bytes = input.tellg();
  const auto expected = static_cast<std::streamoff>(splashWidth * splashHeight * 2);
  if (bytes != expected) throw std::runtime_error("invalid splash artwork dimensions");
  input.seekg(0);
  std::vector<std::uint16_t> pixels(splashWidth * splashHeight);
  input.read(reinterpret_cast<char*>(pixels.data()), bytes);
  if (!input) throw std::runtime_error("could not read splash artwork");
  return pixels;
}

class Framebuffer {
public:
  explicit Framebuffer(const char* path)
  {
    fd_ = ::open(path, O_RDWR);
    if (fd_ < 0 || ioctl(fd_, FBIOGET_FSCREENINFO, &fixed_) < 0 ||
        ioctl(fd_, FBIOGET_VSCREENINFO, &variable_) < 0)
      throw std::runtime_error("framebuffer unavailable");
    size_ = fixed_.smem_len;
    data_ = static_cast<std::uint8_t*>(mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0));
    if (data_ == MAP_FAILED) throw std::runtime_error("could not map framebuffer");
  }
  ~Framebuffer()
  {
    if (data_ != MAP_FAILED) munmap(data_, size_);
    if (fd_ >= 0) close(fd_);
  }

  void show(const std::vector<std::uint16_t>& artwork)
  {
    const bool portrait = variable_.yres > variable_.xres;
    const int logicalWidth = portrait ? variable_.yres : variable_.xres;
    const int logicalHeight = portrait ? variable_.xres : variable_.yres;
    if (logicalWidth != splashWidth || logicalHeight != splashHeight)
      throw std::runtime_error("unsupported framebuffer dimensions");
    if (variable_.bits_per_pixel != 16 && variable_.bits_per_pixel != 32)
      throw std::runtime_error("unsupported framebuffer format");

    const std::size_t bytesPerPixel = static_cast<std::size_t>(variable_.bits_per_pixel / 8);
    const std::size_t stride = fixed_.line_length;
    const std::size_t frameOffset = static_cast<std::size_t>(variable_.yoffset) * stride;
    const std::size_t frameBytes = static_cast<std::size_t>(variable_.yres) * stride;
    if ((static_cast<std::size_t>(variable_.xoffset) + variable_.xres) * bytesPerPixel > stride ||
        frameOffset + frameBytes > size_)
      throw std::runtime_error("unsupported framebuffer layout");

    // Rotate/convert in cached RAM and blit once to avoid 921k uncached
    // column-major writes directly across the mmap'd framebuffer.
    std::vector<std::uint8_t> staging(frameBytes, 0);
    const auto writePixel = [&](std::uint8_t* destination, std::uint16_t rgb565) {
      if (bytesPerPixel == 2) {
        std::memcpy(destination, &rgb565, sizeof(rgb565));
      } else {
        const std::uint32_t red = (rgb565 >> 11) & 0x1f;
        const std::uint32_t green = (rgb565 >> 5) & 0x3f;
        const std::uint32_t blue = rgb565 & 0x1f;
        const std::uint32_t pixel =
          ((red * 255 / 31) << variable_.red.offset) |
          ((green * 255 / 63) << variable_.green.offset) |
          ((blue * 255 / 31) << variable_.blue.offset);
        std::memcpy(destination, &pixel, sizeof(pixel));
      }
    };

    if (portrait) {
      // Match the pedal UI's LV_DISPLAY_ROTATION_270 presentation while writing
      // sequentially along each physical scanline.
      for (int physicalY = 0; physicalY < splashWidth; ++physicalY) {
        std::uint8_t* row = staging.data() + static_cast<std::size_t>(physicalY) * stride +
          static_cast<std::size_t>(variable_.xoffset) * bytesPerPixel;
        for (int physicalX = 0; physicalX < splashHeight; ++physicalX) {
          const int y = static_cast<int>(variable_.xres) - 1 - physicalX;
          writePixel(row + static_cast<std::size_t>(physicalX) * bytesPerPixel,
                     artwork[static_cast<std::size_t>(y) * splashWidth + physicalY]);
        }
      }
    } else {
      for (int y = 0; y < splashHeight; ++y) {
        std::uint8_t* row = staging.data() + static_cast<std::size_t>(y) * stride +
          static_cast<std::size_t>(variable_.xoffset) * bytesPerPixel;
        for (int x = 0; x < splashWidth; ++x) {
          writePixel(row + static_cast<std::size_t>(x) * bytesPerPixel,
                     artwork[static_cast<std::size_t>(y) * splashWidth + x]);
        }
      }
    }

    std::memcpy(data_ + frameOffset, staging.data(), staging.size());
  }

private:
  int fd_{-1};
  std::size_t size_{};
  std::uint8_t* data_{reinterpret_cast<std::uint8_t*>(MAP_FAILED)};
  fb_fix_screeninfo fixed_{};
  fb_var_screeninfo variable_{};
};
} // namespace

int main(int argc, char** argv)
{
  const int tty = ::open("/dev/tty1", O_RDWR | O_CLOEXEC);
  if (tty >= 0) ioctl(tty, KDSETMODE, KD_GRAPHICS);
  try {
    const char* framebuffer = argc > 1 ? argv[1] : "/dev/fb0";
    const char* artwork = argc > 2 ? argv[2] : "/usr/share/ardor-pedal/ardor-splash.rgb565";
    Framebuffer fb(framebuffer);
    fb.show(loadSplash(artwork));
  } catch (...) {
    if (tty >= 0) close(tty);
    return 1;
  }
  if (tty >= 0) close(tty);
  return 0;
}
