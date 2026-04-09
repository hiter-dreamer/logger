#include "logger/sinks/effective_decoder.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string_view>

#include "compress/zstd_compress.h"
#include "crypt/aes_crypt.h"
#include "crypt/crypt.h"

namespace logger {

namespace {

std::string BuildDecodeErrorMessage(const char* stage,
                                    const std::filesystem::path& file_path,
                                    size_t offset) {
  std::ostringstream message_stream;
  message_stream << "DecodeEffectiveArchiveFile " << stage
                 << " failed, file_path=" << file_path.string()
                 << ", offset=" << offset;
  return message_stream.str();
}

std::string ReadBinaryFile(const std::filesystem::path& file_path) {
  std::ifstream ifs(file_path, std::ios::binary);
  if (!ifs.is_open()) {
    throw std::runtime_error(BuildDecodeErrorMessage("open", file_path, 0));
  }
  return std::string((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
}

void ValidateActiveChunkHeader(const ActiveChunkHeader& header,
                               const std::filesystem::path& file_path,
                               size_t offset) {
  if (header.magic != ActiveChunkHeader::kMagic) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_chunk_magic", file_path, offset));
  }
  if (header.version != ActiveChunkHeader::kVersion) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_chunk_version", file_path, offset));
  }
  if (header.compression_algorithm !=
          static_cast<uint16_t>(EffectiveCompressionAlgorithm::kNone) &&
      header.compression_algorithm !=
          static_cast<uint16_t>(EffectiveCompressionAlgorithm::kZstd)) {
    throw std::runtime_error(BuildDecodeErrorMessage(
        "unsupported_chunk_compression", file_path, offset));
  }
}

void ValidateArchiveHeader(const ArchiveFileHeader& header,
                           const std::filesystem::path& file_path) {
  if (header.magic != ArchiveFileHeader::kMagic) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_archive_magic", file_path, 0));
  }
  if (header.version != ArchiveFileHeader::kVersion) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_archive_version", file_path, 0));
  }
  if (header.compression_algorithm !=
      static_cast<uint16_t>(EffectiveCompressionAlgorithm::kZstd)) {
    throw std::runtime_error(BuildDecodeErrorMessage(
        "unsupported_archive_compression", file_path, 0));
  }
  if (header.encryption_algorithm !=
      static_cast<uint16_t>(EffectiveEncryptionAlgorithm::kAesGcm)) {
    throw std::runtime_error(BuildDecodeErrorMessage(
        "unsupported_archive_encryption", file_path, 0));
  }
  if (header.pub_key_size > sizeof(header.pub_key)) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_archive_pub_key_size", file_path, 0));
  }
}

void ValidatePayloadSize(uint64_t payload_size, size_t remaining_file_bytes,
                         const std::filesystem::path& file_path,
                         size_t offset, const char* stage) {
  if (payload_size > remaining_file_bytes) {
    throw std::runtime_error(BuildDecodeErrorMessage(stage, file_path, offset));
  }
}

void ParseRecordStream(std::string_view record_stream,
                       const std::filesystem::path& file_path,
                       size_t base_offset,
                       std::vector<EffectiveMsg>* decoded_items) {
  if (decoded_items == nullptr) {
    throw std::invalid_argument("ParseRecordStream decoded_items is null");
  }

  size_t record_offset = 0;
  while (record_offset < record_stream.size()) {
    if (record_stream.size() - record_offset < sizeof(uint32_t)) {
      throw std::runtime_error(BuildDecodeErrorMessage(
          "record_length_truncated", file_path, base_offset + record_offset));
    }

    uint32_t record_size = 0;
    std::memcpy(&record_size, record_stream.data() + record_offset,
                sizeof(record_size));
    record_offset += sizeof(record_size);
    if (record_stream.size() - record_offset < record_size) {
      throw std::runtime_error(BuildDecodeErrorMessage(
          "record_payload_truncated", file_path, base_offset + record_offset));
    }

    EffectiveMsg parsed_message;
    if (!parsed_message.ParseFromArray(record_stream.data() + record_offset,
                                       static_cast<int>(record_size))) {
      throw std::runtime_error(BuildDecodeErrorMessage(
          "parse_effective_msg", file_path, base_offset + record_offset));
    }
    decoded_items->push_back(std::move(parsed_message));
    record_offset += record_size;
  }
}

DecodedEffectiveChunk DecodeActiveChunk(
    const ActiveChunkHeader& header, std::string_view stored_chunk_payload,
    const std::filesystem::path& file_path, size_t payload_file_offset) {
  std::string decompressed_chunk_storage;
  std::string_view record_stream = stored_chunk_payload;
  if (header.compression_algorithm ==
      static_cast<uint16_t>(EffectiveCompressionAlgorithm::kZstd)) {
    compress::ZstdCompress chunk_compressor;
    chunk_compressor.ResetDecompressStream();
    try {
      decompressed_chunk_storage = chunk_compressor.Decompress(
          stored_chunk_payload.data(), stored_chunk_payload.size());
    } catch (const std::exception&) {
      throw std::runtime_error(BuildDecodeErrorMessage(
          "decompress_chunk_payload", file_path, payload_file_offset));
    }
    record_stream = decompressed_chunk_storage;
  }

  DecodedEffectiveChunk decoded_chunk;
  decoded_chunk.header = header;
  decoded_chunk.items.reserve(header.record_count);
  ParseRecordStream(record_stream, file_path, payload_file_offset,
                    &decoded_chunk.items);
  return decoded_chunk;
}

std::vector<DecodedEffectiveChunk> DecodeActiveChunkStream(
    std::string_view file_bytes, const std::filesystem::path& file_path) {
  std::vector<DecodedEffectiveChunk> decoded_chunks;
  size_t file_offset = 0;

  while (file_offset < file_bytes.size()) {
    if (file_bytes.size() - file_offset < sizeof(ActiveChunkHeader)) {
      throw std::runtime_error(BuildDecodeErrorMessage(
          "chunk_header_truncated", file_path, file_offset));
    }

    ActiveChunkHeader chunk_header;
    std::memcpy(&chunk_header, file_bytes.data() + file_offset,
                sizeof(chunk_header));
    ValidateActiveChunkHeader(chunk_header, file_path, file_offset);
    file_offset += sizeof(chunk_header);
    ValidatePayloadSize(chunk_header.payload_size,
                        file_bytes.size() - file_offset, file_path, file_offset,
                        "chunk_payload_exceeds_remaining_file");
    const std::string_view chunk_payload(
        file_bytes.data() + file_offset,
        static_cast<size_t>(chunk_header.payload_size));
    const size_t payload_file_offset = file_offset;
    file_offset += chunk_payload.size();
    decoded_chunks.push_back(
        DecodeActiveChunk(chunk_header, chunk_payload, file_path,
                          payload_file_offset));
  }

  return decoded_chunks;
}

} // namespace

std::vector<DecodedEffectiveChunk>
DecodeEffectiveArchiveFile(const std::filesystem::path& file_path,
                           const std::string& receiver_private_key) {
  const std::string file_bytes = ReadBinaryFile(file_path);
  if (file_bytes.size() < sizeof(ArchiveFileHeader)) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("archive_header_truncated", file_path, 0));
  }

  ArchiveFileHeader archive_header;
  std::memcpy(&archive_header, file_bytes.data(), sizeof(archive_header));
  ValidateArchiveHeader(archive_header, file_path);
  ValidatePayloadSize(archive_header.payload_size,
                      file_bytes.size() - sizeof(archive_header), file_path, 0,
                      "archive_payload_exceeds_remaining_file");

  const std::string sender_public_key(archive_header.pub_key,
                                      archive_header.pub_key_size);
  const std::string shared_secret =
      crypt::GenECDHSharedSecret(receiver_private_key, sender_public_key);
  crypt::AESCrypt cryptor(shared_secret);

  const std::string_view encrypted_payload(
      file_bytes.data() + sizeof(archive_header),
      static_cast<size_t>(archive_header.payload_size));
  std::string compressed_bytes;
  try {
    compressed_bytes =
        cryptor.Decrypt(encrypted_payload.data(), encrypted_payload.size());
  } catch (const std::exception&) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("decrypt_archive_payload", file_path, 0));
  }

  compress::ZstdCompress compressor;
  compressor.ResetDecompressStream();
  std::string original_log_bytes;
  try {
    original_log_bytes =
        compressor.Decompress(compressed_bytes.data(), compressed_bytes.size());
  } catch (const std::exception&) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("decompress_archive_payload", file_path, 0));
  }

  if (archive_header.original_size != 0 &&
      original_log_bytes.size() != archive_header.original_size) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("archive_original_size_mismatch", file_path, 0));
  }

  return DecodeActiveChunkStream(original_log_bytes, file_path);
}

} // namespace logger
