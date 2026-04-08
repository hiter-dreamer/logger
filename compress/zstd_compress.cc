#include "compress/zstd_compress.h"

#include <array>
#include <cstdint>
#include <sstream>
#include <stdexcept>

namespace {

constexpr size_t kDecompressBufferSize = 4096;
std::string BuildZstdErrorMessage(const char* operation, size_t code) {
  std::ostringstream stream;
  stream << operation << " failed with zstd code=" << code
         << ", message=" << ZSTD_getErrorName(code);
  return stream.str();
}

void ValidateZstdResult(const char* operation, size_t result) {
  if (ZSTD_isError(result) != 0) {
    throw std::runtime_error(BuildZstdErrorMessage(operation, result));
  }
}

} // namespace

namespace logger {
namespace compress {

ZstdCompress::ZstdCompress() : ZstdCompress(1) {}

ZstdCompress::ZstdCompress(int compression_level)
    : cctx_(ZSTD_createCCtx()),
      dctx_(ZSTD_createDCtx()),
      compression_level_(compression_level),
      compress_stream_finished_(false) {
  if (cctx_ == nullptr) {
    throw std::runtime_error("ZSTD_createCCtx returned null");
  }
  if (dctx_ == nullptr) {
    throw std::runtime_error("ZSTD_createDCtx returned null");
  }

  ValidateZstdResult("ZSTD_CCtx_setParameter",
                     ZSTD_CCtx_setParameter(cctx_.get(),
                                            ZSTD_c_compressionLevel,
                                            compression_level_));
}

void ZstdCompress::ResetCompressStream() {
  if (cctx_ == nullptr) {
    throw std::runtime_error("Zstd compress context is not initialized");
  }

  ValidateZstdResult("ZSTD_CCtx_reset",
                     ZSTD_CCtx_reset(cctx_.get(), ZSTD_reset_session_only));
  ValidateZstdResult("ZSTD_CCtx_setParameter",
                     ZSTD_CCtx_setParameter(cctx_.get(),
                                            ZSTD_c_compressionLevel,
                                            compression_level_));
  compress_stream_finished_ = false;
}

void ZstdCompress::ResetDecompressStream() {
  if (dctx_ == nullptr) {
    throw std::runtime_error("Zstd decompress context is not initialized");
  }

  ValidateZstdResult("ZSTD_DCtx_reset",
                     ZSTD_DCtx_reset(dctx_.get(), ZSTD_reset_session_only));
}

bool ZstdCompress::IsCompressed(const void* input, size_t input_size) const {
  if (input == nullptr || input_size < 4) {
    return false;
  }

  const auto* bytes = static_cast<const uint8_t*>(input);
  return bytes[0] == 0x28U && bytes[1] == 0xb5U && bytes[2] == 0x2fU &&
         bytes[3] == 0xfdU;
}

size_t ZstdCompress::Compress(const void* input, size_t input_size,
                              void* output, size_t output_size) {
  if (input == nullptr || input_size == 0) {
    throw std::invalid_argument("Compress input is null or empty");
  }
  if (output == nullptr) {
    throw std::invalid_argument("Compress output is null");
  }
  if (cctx_ == nullptr) {
    throw std::runtime_error("Zstd compress context is not initialized");
  }
  if (compress_stream_finished_) {
    throw std::runtime_error(
        "Compress stream is already finished; reset before compressing a new stream");
  }

  ZSTD_inBuffer input_buffer = {input, input_size, 0};
  ZSTD_outBuffer output_buffer = {output, output_size, 0};

  for (;;) {
    const size_t ret = ZSTD_compressStream2(cctx_.get(), &output_buffer,
                                            &input_buffer, ZSTD_e_flush);
    ValidateZstdResult("ZSTD_compressStream2", ret);

    if (ret == 0) {
      break;
    }
    if (output_buffer.pos == output_buffer.size) {
      throw std::runtime_error("ZSTD_compressStream2 output buffer is "
                               "exhausted before compression completes");
    }
  }

  return output_buffer.pos;
}

size_t ZstdCompress::FinishCompressStream(void* output, size_t output_size) {
  if (output == nullptr) {
    throw std::invalid_argument("FinishCompressStream output is null");
  }
  if (cctx_ == nullptr) {
    throw std::runtime_error("Zstd compress context is not initialized");
  }
  if (compress_stream_finished_) {
    throw std::runtime_error(
        "Compress stream is already finished; reset before finishing a new stream");
  }

  ZSTD_inBuffer input_buffer = {nullptr, 0, 0};
  ZSTD_outBuffer output_buffer = {output, output_size, 0};

  for (;;) {
    const size_t ret = ZSTD_compressStream2(cctx_.get(), &output_buffer,
                                            &input_buffer, ZSTD_e_end);
    ValidateZstdResult("ZSTD_compressStream2 finish", ret);

    if (ret == 0) {
      compress_stream_finished_ = true;
      break;
    }
    if (output_buffer.pos == output_buffer.size) {
      throw std::runtime_error(
          "ZSTD_compressStream2 finish output buffer is exhausted before stream end");
    }
  }

  return output_buffer.pos;
}

std::string ZstdCompress::Decompress(const void* data, size_t size) {
  if (data == nullptr || size == 0) {
    throw std::invalid_argument("Decompress input is null or empty");
  }
  if (dctx_ == nullptr) {
    throw std::runtime_error("Zstd decompress context is not initialized");
  }

  std::string output;
  ZSTD_inBuffer input_buffer = {data, size, 0};

  while (input_buffer.pos < input_buffer.size) {
    std::array<char, kDecompressBufferSize> buffer{};
    ZSTD_outBuffer output_buffer = {buffer.data(), buffer.size(), 0};
    const size_t ret =
        ZSTD_decompressStream(dctx_.get(), &output_buffer, &input_buffer);
    ValidateZstdResult("ZSTD_decompressStream", ret);

    output.append(buffer.data(), output_buffer.pos);
    if (ret == 0) {
      break;
    }
  }

  return output;
}

size_t ZstdCompress::CompressBound(size_t input_size) {
  return ZSTD_compressBound(input_size);
}

} // namespace compress
} // namespace logger
