#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "logger/sinks/effective_protocol.h"
#include "proto/effective_msg.pb.h"

namespace logger {

struct DecodedEffectiveChunk {
  ActiveChunkHeader header;
  std::vector<EffectiveMsg> items;
};

std::vector<DecodedEffectiveChunk>
DecodeEffectiveArchiveFile(const std::filesystem::path& file_path,
                           const std::string& receiver_private_key);

} // namespace logger
