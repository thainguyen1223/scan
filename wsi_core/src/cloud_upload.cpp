// Prevent Windows min/max macros from conflicting with std::min/max
#ifdef _WIN32
#define NOMINMAX
#endif

#include "cloud_upload.h"
#include <curl/curl.h>
#include <openssl/sha.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cstring>

namespace wsi {

static std::string sha256(const std::vector<unsigned char>& data) {
    unsigned char hash[SHA256_DIGEST_LENGTH];
    SHA256(data.data(), data.size(), hash);
    std::ostringstream ss;
    for (int i = 0; i < SHA256_DIGEST_LENGTH; ++i) {
        ss << std::hex << std::setw(2) << std::setfill('0') << (int)hash[i];
    }
    return ss.str();
}

bool uploadFileChunked(const std::string& url,
                       const std::string& filePath,
                       std::size_t chunkSize) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file) {
        std::cerr << "Cannot open file: " << filePath << std::endl;
        return false;
    }

    // Get total size
    file.seekg(0, std::ios::end);
    std::size_t totalSize = file.tellg();
    file.seekg(0, std::ios::beg);

    std::size_t offset = 0;
    std::vector<unsigned char> buffer(chunkSize);

    // Helper struct to track read progress for curl callback
    struct ReadContext {
        const unsigned char* data;
        std::size_t size;
        std::size_t pos;
    };

    while (offset < totalSize) {
        std::size_t toRead = std::min(chunkSize, totalSize - offset);
        file.read(reinterpret_cast<char*>(buffer.data()), toRead);
        std::size_t readBytes = static_cast<std::size_t>(file.gcount());
        if (readBytes == 0) {
            if (file.eof()) break;
            if (file.fail()) {
                std::cerr << "File read error at offset " << offset << std::endl;
                return false;
            }
            break;
        }
        buffer.resize(readBytes);
        std::string checksum = sha256(buffer);

        CURL* curl = curl_easy_init();
        if (!curl) {
            std::cerr << "curl init failed" << std::endl;
            return false;
        }
        struct curl_slist* headers = nullptr;
        std::ostringstream range;
        range << "Content-Range: bytes " << offset << "-" << (offset + readBytes - 1) << "/" << totalSize;
        headers = curl_slist_append(headers, range.str().c_str());
        headers = curl_slist_append(headers, ("X-Checksum: " + checksum).c_str());

        // Setup read context to track progress
        ReadContext ctx{buffer.data(), readBytes, 0};

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
        curl_easy_setopt(curl, CURLOPT_READFUNCTION,
            [](char* ptr, size_t size, size_t nmemb, void* userdata) -> size_t {
                ReadContext* ctx = static_cast<ReadContext*>(userdata);
                if (!ctx || !ctx->data) return CURL_READFUNC_ABORT;

                std::size_t remaining = ctx->size - ctx->pos;
                if (remaining == 0) return 0;  // EOF

                std::size_t max = size * nmemb;
                std::size_t toCopy = std::min(max, remaining);
                std::memcpy(ptr, ctx->data + ctx->pos, toCopy);
                ctx->pos += toCopy;
                return toCopy;
            });
        curl_easy_setopt(curl, CURLOPT_READDATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_INFILESIZE_LARGE, (curl_off_t)readBytes);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        CURLcode res = curl_easy_perform(curl);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        if (res != CURLE_OK) {
            std::cerr << "Upload failed at offset " << offset << ": " << curl_easy_strerror(res) << std::endl;
            return false;
        }
        offset += readBytes;
        buffer.resize(chunkSize); // reset size for next iteration
    }
    return true;
}

} // namespace wsi
