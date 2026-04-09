#include "logger/sinks/effective_decoder.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>

#include "compress/zstd_compress.h"
#include "crypt/aes_crypt.h"
#include "crypt/crypt.h"

namespace logger {

namespace {

constexpr size_t kGcmNonceBytes = 12;
constexpr size_t kGcmTagBytes = 16;
constexpr size_t kMinGcmBinaryPayloadBytes = kGcmNonceBytes + kGcmTagBytes;

std::string BuildDecodeErrorMessage(const char* stage,
                                    const std::filesystem::path& file_path,
                                    size_t offset) {
  std::ostringstream message_stream;
  message_stream << "DecodeEffectiveLogFile " << stage
                 << " failed, file_path=" << file_path.string()
                 << ", offset=" << offset;
  return message_stream.str();
}

void ValidateChunkHeader(const EffectiveChunkHeader& header,
                         const std::filesystem::path& file_path,
                         size_t offset) {
  if (header.magic != EffectiveChunkHeader::kMagic) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_chunk_magic", file_path, offset));
  }
  if (header.version != EffectiveChunkHeader::kVersion) {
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
  if (header.encryption_algorithm !=
          static_cast<uint16_t>(EffectiveEncryptionAlgorithm::kNone) &&
      header.encryption_algorithm !=
          static_cast<uint16_t>(EffectiveEncryptionAlgorithm::kAesGcm)) {
    throw std::runtime_error(BuildDecodeErrorMessage(
        "unsupported_chunk_encryption", file_path, offset));
  }
  if (header.pub_key_size > sizeof(header.pub_key)) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_chunk_pub_key_size", file_path,
                                offset));
  }
}

void ValidateChunkPayloadSize(uint64_t chunk_size,
                              size_t remaining_file_bytes,
                              const std::filesystem::path& file_path,
                              size_t offset) {
  if (chunk_size > remaining_file_bytes) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("chunk_payload_exceeds_remaining_file",
                                file_path, offset));
  }
}

void ValidateItemHeader(const EffectiveItemHeader& header,
                        const EffectiveChunkHeader& chunk_header,
                        const std::filesystem::path& file_path, size_t offset) {
  if (header.magic != EffectiveItemHeader::kMagic) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_item_magic", file_path, offset));
  }
  if (header.version != EffectiveItemHeader::kVersion) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("invalid_item_version", file_path, offset));
  }
  if (chunk_header.encryption_algorithm ==
          static_cast<uint16_t>(EffectiveEncryptionAlgorithm::kAesGcm) &&
      header.size < kMinGcmBinaryPayloadBytes) {
    throw std::runtime_error(BuildDecodeErrorMessage(
        "item_payload_too_small_for_gcm", file_path, offset));
  }
}

std::string DecompressItemPayloadWithBoundaryRecovery(
    compress::ZstdCompress* compressor, std::string_view compressed_data,
    const std::filesystem::path& file_path, size_t offset) {
  if (compressor == nullptr) {
    throw std::invalid_argument(
        "DecompressItemPayloadWithBoundaryRecovery compressor is null");
  }
  try {
    return compressor->Decompress(compressed_data.data(), compressed_data.size());
  } catch (const std::exception&) {
    compressor->ResetDecompressStream();
    try {
      return compressor->Decompress(compressed_data.data(), compressed_data.size());
    } catch (const std::exception&) {
      throw std::runtime_error(BuildDecodeErrorMessage("decompress_item_payload",
                                                       file_path, offset));
    }
  }
}

} // namespace

std::vector<DecodedEffectiveChunk>
DecodeEffectiveLogFile(const std::filesystem::path& file_path,
                       const std::string& receiver_private_key) {
  std::ifstream ifs(file_path, std::ios::binary);
  if (!ifs.is_open()) {
    throw std::runtime_error(
        BuildDecodeErrorMessage("open", file_path, 0));
  }
  const size_t file_size = std::filesystem::file_size(file_path);

  std::vector<DecodedEffectiveChunk> decoded_chunks;
  size_t file_offset = 0;

  for (;;) {
    EffectiveChunkHeader chunk_header;
    ifs.read(reinterpret_cast<char*>(&chunk_header), sizeof(chunk_header));
    if (ifs.eof()) {
      break;
    }
    if (!ifs.good()) {
      throw std::runtime_error(
          BuildDecodeErrorMessage("read_chunk_header", file_path, file_offset));
    }
    ValidateChunkHeader(chunk_header, file_path, file_offset);
    file_offset += sizeof(chunk_header);
    ValidateChunkPayloadSize(chunk_header.size, file_size - file_offset,
                             file_path, file_offset);

    std::string chunk_payload(static_cast<size_t>(chunk_header.size), '\0');
    ifs.read(chunk_payload.data(), static_cast<std::streamsize>(chunk_payload.size()));
    if (!ifs.good()) {
      throw std::runtime_error(
          BuildDecodeErrorMessage("read_chunk_payload", file_path, file_offset));
    }
    file_offset += chunk_payload.size();

    std::unique_ptr<crypt::AESCrypt> cryptor;
    if (chunk_header.encryption_algorithm ==
        static_cast<uint16_t>(EffectiveEncryptionAlgorithm::kAesGcm)) {
      const std::string sender_public_key(chunk_header.pub_key,
                                          chunk_header.pub_key_size);
      const std::string shared_secret =
          crypt::GenECDHSharedSecret(receiver_private_key, sender_public_key);
      cryptor = std::make_unique<crypt::AESCrypt>(shared_secret);
    }
    std::unique_ptr<compress::ZstdCompress> compressor;
    if (chunk_header.compression_algorithm ==
        static_cast<uint16_t>(EffectiveCompressionAlgorithm::kZstd)) {
      compressor = std::make_unique<compress::ZstdCompress>();
      compressor->ResetDecompressStream();
    }

    DecodedEffectiveChunk decoded_chunk;
    decoded_chunk.header = chunk_header;

    size_t chunk_offset = 0;
    while (chunk_offset < chunk_payload.size()) {
      EffectiveItemHeader item_header;
      if (chunk_payload.size() - chunk_offset < sizeof(item_header)) {
        throw std::runtime_error(BuildDecodeErrorMessage(
            "item_header_truncated", file_path,
            file_offset - chunk_payload.size() + chunk_offset));
      }
      std::memcpy(&item_header, chunk_payload.data() + chunk_offset,
                  sizeof(item_header));
      ValidateItemHeader(item_header, chunk_header, file_path,
                         file_offset - chunk_payload.size() + chunk_offset);
      chunk_offset += sizeof(item_header);

      if (chunk_payload.size() - chunk_offset < item_header.size) {
        throw std::runtime_error(BuildDecodeErrorMessage(
            "item_payload_truncated", file_path,
            file_offset - chunk_payload.size() + chunk_offset));
      }

      std::string serialized_message;
      if (chunk_header.encryption_algorithm ==
          static_cast<uint16_t>(EffectiveEncryptionAlgorithm::kAesGcm)) {
        const char* encrypted_data = chunk_payload.data() + chunk_offset;
        std::string compressed_data;
        try {
          serialized_message = cryptor->Decrypt(encrypted_data, item_header.size);
        } catch (const std::exception&) {
          throw std::runtime_error(BuildDecodeErrorMessage(
              "decrypt_item_payload", file_path,
              file_offset - chunk_payload.size() + chunk_offset));
        }
      } else {
        serialized_message.assign(chunk_payload.data() + chunk_offset,
                                  item_header.size);
      }

      const size_t item_offset =
          file_offset - chunk_payload.size() + chunk_offset;
      if (chunk_header.compression_algorithm ==
          static_cast<uint16_t>(EffectiveCompressionAlgorithm::kZstd)) {
        serialized_message = DecompressItemPayloadWithBoundaryRecovery(
            compressor.get(), serialized_message, file_path, item_offset);
      }

      EffectiveMsg parsed_message;
      if (!parsed_message.ParseFromArray(serialized_message.data(),
                                         static_cast<int>(serialized_message.size()))) {
        throw std::runtime_error(BuildDecodeErrorMessage(
            "parse_effective_msg", file_path, item_offset));
      }
      decoded_chunk.items.push_back(std::move(parsed_message));
      chunk_offset += item_header.size;
    }

    decoded_chunks.push_back(std::move(decoded_chunk));
  }

  return decoded_chunks;
}

} // namespace logger
