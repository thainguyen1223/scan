#pragma once

#include <string>
#include <vector>

namespace wsi {

// Simple struct representing a chunk of data to be uploaded.
struct UploadChunk {
    std::size_t offset;      // Byte offset in the file
    std::vector<unsigned char> data; // Chunk bytes
    std::string checksum;    // SHA‑256 hex string for integrity verification
};

// Upload a file in chunks to a remote server using HTTP PUT with Content‑Range.
// `url` – base endpoint (e.g., https://storage.example.com/upload)
// `filePath` – local path to the file to upload.
// `chunkSize` – size of each chunk in bytes (default 4 MiB).
// Returns true on success.
bool uploadFileChunked(const std::string& url,
                       const std::string& filePath,
                       std::size_t chunkSize = 4 * 1024 * 1024);

} // namespace wsi
