#include "compress/compress.h"
#include "compress/zlib_compress.h"
#include "compress/zstd_compress.h"

#include <iostream>
#include <string>
#include <vector>

namespace {

int RunCompressionDemo(const std::string& name,
                       logger::compress::Compression& compressor) {
  const std::string chunk_one =
      "mini logger compress demo chunk one. "
      "mini logger compress demo chunk one. "
      "mini logger compress demo chunk one. ";
  const std::string chunk_two =
      "stream chunk number two. stream chunk number two. "
      "stream chunk number two.";
  const std::string input = chunk_one + chunk_two;

  compressor.ResetCompressStream();

  const size_t first_bound = compressor.CompressBound(chunk_one.size());
  std::vector<unsigned char> first_chunk(first_bound);
  const size_t first_size =
      compressor.Compress(chunk_one.data(), chunk_one.size(), first_chunk.data(),
                          first_chunk.size());
  first_chunk.resize(first_size);

  const size_t second_bound = compressor.CompressBound(chunk_two.size());
  std::vector<unsigned char> second_chunk(second_bound);
  const size_t second_size =
      compressor.Compress(chunk_two.data(), chunk_two.size(),
                          second_chunk.data(), second_chunk.size());
  second_chunk.resize(second_size);

  const size_t finish_bound = compressor.CompressBound(0) + 64;
  std::vector<unsigned char> finished_chunk(finish_bound);
  const size_t finish_size =
      compressor.FinishCompressStream(finished_chunk.data(),
                                      finished_chunk.size());
  finished_chunk.resize(finish_size);

  std::vector<unsigned char> compressed_stream;
  compressed_stream.reserve(first_chunk.size() + second_chunk.size() +
                            finished_chunk.size());
  compressed_stream.insert(compressed_stream.end(), first_chunk.begin(),
                           first_chunk.end());
  compressed_stream.insert(compressed_stream.end(), second_chunk.begin(),
                           second_chunk.end());
  compressed_stream.insert(compressed_stream.end(), finished_chunk.begin(),
                           finished_chunk.end());

  compressor.ResetDecompressStream();
  const std::string decompressed =
      compressor.Decompress(compressed_stream.data(), compressed_stream.size());

  std::cout << '[' << name << ']' << '\n';
  std::cout << "input size=" << input.size() << '\n';
  std::cout << "compressed size=" << compressed_stream.size() << '\n';
  std::cout << "decompressed size=" << decompressed.size() << '\n';
  std::cout << "round trip ok=" << std::boolalpha
            << (decompressed == input) << '\n';
  std::cout << '\n';

  return decompressed == input ? 0 : 1;
}

} // namespace

int main() {
  logger::compress::ZlibCompress zlib_compressor;
  logger::compress::ZstdCompress zstd_compressor;

  const int zlib_status = RunCompressionDemo("zlib", zlib_compressor);
  const int zstd_status = RunCompressionDemo("zstd", zstd_compressor);

  return zlib_status != 0 || zstd_status != 0 ? 1 : 0;
}
