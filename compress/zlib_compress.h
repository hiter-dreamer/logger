#pragma once

#include "compress/compress.h"

#include <memory>

#include <zlib.h>

namespace logger {
namespace compress {
struct ZStreamDeflateDeleter {
  void operator()(z_stream* stream) noexcept {
    if (stream) {
      deflateEnd(stream);
      delete stream;
    }
  }
};

struct ZStreamInflateDeleter {
  void operator()(z_stream* stream) noexcept {
    if (stream) {
      inflateEnd(stream);
      delete stream;
    }
  }
};

class ZlibCompress final : public Compression {
 public:
  ZlibCompress();
  ~ZlibCompress() override = default;

  size_t Compress(const void* input, size_t input_size, void* output,
                  size_t output_size) override;

  size_t FinishCompressStream(void* output, size_t output_size) override;

  std::string Decompress(const void* data, size_t size) override;

  void ResetCompressStream() override;

  void ResetDecompressStream() override;

  size_t CompressBound(size_t input_size) override;

 private:
  bool IsCompressed(const void* data, size_t size) const override;

 private:
  std::unique_ptr<z_stream, ZStreamDeflateDeleter> compress_stream_;
  std::unique_ptr<z_stream, ZStreamInflateDeleter> uncompress_stream_;
  bool compress_stream_finished_;
};

} // namespace compress

} // namespace logger
