#pragma once

#include "compress/compress.h"

#include <cstddef>
#include <memory>

#include <zstd.h>

namespace logger {
namespace compress {
struct ZstdCCtxDeleter {
  void operator()(ZSTD_CCtx* context) noexcept {
    if (context != nullptr) {
      ZSTD_freeCCtx(context);
    }
  }
};

struct ZstdDCtxDeleter {
  void operator()(ZSTD_DCtx* context) noexcept {
    if (context != nullptr) {
      ZSTD_freeDCtx(context);
    }
  }
};

class ZstdCompress final : public Compression {
 public:
  ZstdCompress();
  explicit ZstdCompress(int compression_level);
  ~ZstdCompress() override = default;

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
  std::unique_ptr<ZSTD_CCtx, ZstdCCtxDeleter> cctx_;
  std::unique_ptr<ZSTD_DCtx, ZstdDCtxDeleter> dctx_;
  int compression_level_;
  bool compress_stream_finished_;
};
} // namespace compress

} // namespace logger
