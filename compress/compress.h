#pragma once

#include <string>

namespace logger {
namespace compress {
// 流式压缩接口。实例会持有压缩与解压上下文状态，
// 适合同一条连续数据流的增量处理；处理新的独立数据流前应显式 reset。
class Compression {
 public:
  virtual ~Compression() = default;

  virtual size_t Compress(const void* input, size_t input_size, void* output,
                          size_t output_size) = 0;

  virtual size_t FinishCompressStream(void* output, size_t output_size) = 0;

  virtual size_t CompressBound(size_t input_size) = 0;

  virtual std::string Decompress(const void* data, size_t size) = 0;

  virtual void ResetCompressStream() = 0;

  virtual void ResetDecompressStream() = 0;

 protected:
  virtual bool IsCompressed(const void* data, size_t size) const = 0;
};
} // namespace compress

} // namespace logger
