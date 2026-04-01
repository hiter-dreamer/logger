#include "compress/zlib_compress.h"

#include <array>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace logger {
namespace compress {
namespace {

constexpr size_t kDecompressBufferSize = 4096;

enum class CompressionFormat {
  kUnknown,
  kZlib,
  kGzip,
};

std::string BuildZlibErrorMessage(const char* operation, int code) {
  std::ostringstream stream;
  stream << operation << " failed with zlib code=" << code;
  return stream.str();
}

uInt ToZlibSize(size_t size, const char* field_name) {
  if (size > static_cast<size_t>(std::numeric_limits<uInt>::max())) {
    std::ostringstream stream;
    stream << field_name << " exceeds zlib uInt range, size=" << size;
    throw std::overflow_error(stream.str());
  }
  return static_cast<uInt>(size);
}

CompressionFormat DetectCompressionFormat(const void* input,
                                          size_t input_size) {
  if (input == nullptr || input_size < 2) {
    return CompressionFormat::kUnknown;
  }

  const auto* bytes = static_cast<const unsigned char*>(input);
  if (bytes[0] == 0x1fU && bytes[1] == 0x8bU) {
    return CompressionFormat::kGzip;
  }
  const uint16_t magic =
      static_cast<uint16_t>(bytes[0]) | (static_cast<uint16_t>(bytes[1]) << 8U);
  if (magic == 0x9c78 || magic == 0xda78 || magic == 0x5e78 ||
      magic == 0x0178) {
    return CompressionFormat::kZlib;
  }
  return CompressionFormat::kUnknown;
}

} // namespace

ZlibCompress::ZlibCompress() : compress_stream_finished_(false) {
  ResetCompressStream();
  ResetDecompressStream();
}

// 压缩时通常可以预估上界，所以先分配好buffer再往里边写
size_t ZlibCompress::Compress(const void* input, size_t input_size,
                              void* output, size_t output_size) {
  if (input == nullptr) {
    throw std::invalid_argument("Compress input is null");
  }
  if (output == nullptr) {
    throw std::invalid_argument("Compress output is null");
  }
  if (compress_stream_ == nullptr) {
    throw std::runtime_error("Compress stream is not initialized");
  }
  if (compress_stream_finished_) {
    throw std::runtime_error("Compress stream is already finished; reset "
                             "before compressing a new stream");
  }

  compress_stream_->next_in = static_cast<Bytef*>(const_cast<void*>(input));
  compress_stream_->avail_in = ToZlibSize(input_size, "Compress input_size");

  compress_stream_->next_out = static_cast<Bytef*>(output);
  compress_stream_->avail_out = ToZlibSize(output_size, "Compress output_size");

  for (;;) {
    const int ret = deflate(compress_stream_.get(), Z_SYNC_FLUSH);
    if (ret != Z_OK && ret != Z_BUF_ERROR && ret != Z_STREAM_END) {
      throw std::runtime_error(BuildZlibErrorMessage("deflate", ret));
    }

    if (compress_stream_->avail_out == 0U) {
      throw std::runtime_error(
          "deflate output buffer is exhausted before compression completes");
    }
    if (ret == Z_STREAM_END || compress_stream_->avail_in == 0U) {
      break;
    }
    if (ret == Z_BUF_ERROR) {
      throw std::runtime_error(
          "deflate made no progress with remaining input data");
    }
  }

  return output_size - compress_stream_->avail_out;
}

size_t ZlibCompress::FinishCompressStream(void* output, size_t output_size) {
  if (output == nullptr) {
    throw std::invalid_argument("FinishCompressStream output is null");
  }
  if (compress_stream_ == nullptr) {
    throw std::runtime_error("Compress stream is not initialized");
  }
  if (compress_stream_finished_) {
    throw std::runtime_error("Compress stream is already finished; reset "
                             "before finishing a new stream");
  }

  compress_stream_->next_in = Z_NULL;
  compress_stream_->avail_in = 0;
  compress_stream_->next_out = static_cast<Bytef*>(output);
  compress_stream_->avail_out =
      ToZlibSize(output_size, "FinishCompressStream output_size");

  for (;;) {
    const int ret = deflate(compress_stream_.get(), Z_FINISH);
    if (ret != Z_OK && ret != Z_BUF_ERROR && ret != Z_STREAM_END) {
      throw std::runtime_error(BuildZlibErrorMessage("deflate finish", ret));
    }
    if (ret == Z_STREAM_END) {
      compress_stream_finished_ = true;
      break;
    }
    if (compress_stream_->avail_out == 0U) {
      throw std::runtime_error(
          "deflate finish output buffer is exhausted before stream end");
    }
    if (ret == Z_BUF_ERROR) {
      throw std::runtime_error(
          "deflate finish made no progress before reaching stream end");
    }
  }

  return output_size - compress_stream_->avail_out;
}

// 解压大小往往不确定，所以让内部动态拼接然后返回
std::string ZlibCompress::Decompress(const void* input, size_t input_size) {
  if (input == nullptr) {
    throw std::invalid_argument("Decompress input is null");
  }
  if (uncompress_stream_ == nullptr) {
    throw std::runtime_error("Decompress stream is not initialized");
  }

  uncompress_stream_->next_in = static_cast<Bytef*>(const_cast<void*>(input));
  uncompress_stream_->avail_in =
      ToZlibSize(input_size, "Decompress input_size");

  std::string output;
  while (uncompress_stream_->avail_in > 0) {
    std::array<char, kDecompressBufferSize> buffer{};
    uncompress_stream_->next_out = reinterpret_cast<Bytef*>(buffer.data());
    uncompress_stream_->avail_out = sizeof(buffer);

    const int ret = inflate(uncompress_stream_.get(), Z_SYNC_FLUSH);
    if (ret != Z_OK && ret != Z_STREAM_END) {
      throw std::runtime_error(BuildZlibErrorMessage("inflate", ret));
    }
    output.append(buffer.data(),
                  sizeof(buffer) - uncompress_stream_->avail_out);
    if (ret == Z_STREAM_END) {
      break;
    }
  }
  return output;
}

bool ZlibCompress::IsCompressed(const void* input, size_t input_size) const {
  const CompressionFormat format = DetectCompressionFormat(input, input_size);
  return format == CompressionFormat::kZlib ||
         format == CompressionFormat::kGzip;
}

// 清除内部状态，处理下一次压缩
void ZlibCompress::ResetCompressStream() {
  compress_stream_ =
      std::unique_ptr<z_stream, ZStreamDeflateDeleter>(new z_stream{});
  compress_stream_->zalloc = Z_NULL;
  compress_stream_->zfree = Z_NULL;
  compress_stream_->opaque = Z_NULL;

  const int ret =
      deflateInit2(compress_stream_.get(), Z_BEST_COMPRESSION, Z_DEFLATED,
                   MAX_WBITS, MAX_MEM_LEVEL, Z_DEFAULT_STRATEGY);
  if (ret != Z_OK) {
    compress_stream_.reset();
    throw std::runtime_error(BuildZlibErrorMessage("deflateInit2", ret));
  }
  compress_stream_finished_ = false;
}
// 清除内部状态，处理下一次解压
void ZlibCompress::ResetDecompressStream() {
  uncompress_stream_ =
      std::unique_ptr<z_stream, ZStreamInflateDeleter>(new z_stream{});
  uncompress_stream_->zalloc = Z_NULL;
  uncompress_stream_->zfree = Z_NULL;
  uncompress_stream_->opaque = Z_NULL;
  uncompress_stream_->avail_in = 0;
  uncompress_stream_->next_in = Z_NULL;
  const int ret = inflateInit2(uncompress_stream_.get(), MAX_WBITS | 32);
  if (ret != Z_OK) {
    uncompress_stream_.reset();
    throw std::runtime_error(BuildZlibErrorMessage("inflateInit2", ret));
  }
}

size_t ZlibCompress::CompressBound(size_t input_size) {
  return compressBound(
      static_cast<uLong>(ToZlibSize(input_size, "CompressBound input_size")));
}

} // namespace compress

} // namespace logger
