#pragma once

#include "io/FastTileCodec.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace yh::io {

// YHPJ v2 企业级分块二进制工程容器格式定义（64-bit 偏移、去重分块存储、尾部提交 + 原子头指针切换）
namespace format_v2 {

inline constexpr std::array<std::uint8_t, 8> kHeaderMagic = {'Y', 'H', 'P', 'J', '\r', '\n', 0x1A, '\n'};
inline constexpr std::array<std::uint8_t, 8> kBookHeaderMagic = {'Y', 'H', 'B', 'K', '\r', '\n', 0x1A, '\n'};
inline constexpr std::array<std::uint8_t, 8> kFooterMagic = {'Y', 'H', 'F', 'T', 'R', 0x00, 0x00, 0x00};

inline constexpr std::uint16_t kFormatMajor = 2;
inline constexpr std::uint16_t kFormatMinor = 0;
inline constexpr std::size_t kHeaderBytes = 64;
inline constexpr std::size_t kFooterBytes = 64;
inline constexpr std::size_t kBlobEntryBytes = 32;
inline constexpr std::size_t kTileMapRecordBytes = 12;

enum class BlobKind : std::uint8_t {
    TileRgba8Premul = 0,
    TileAlpha8 = 1,
    TileMap = 2,
    AutoColorLut3D = 3,
    PreviewRgba8 = 4,
};

enum HeaderFlags : std::uint32_t {
    kHeaderFlagNone = 0,
    kHeaderFlagHasPreview = 1U << 0,
    kHeaderFlagCompacted = 1U << 1,
};

struct FileHeaderV2 {
    std::uint16_t formatMajor = kFormatMajor;
    std::uint16_t formatMinor = kFormatMinor;
    std::uint32_t headerFlags = kHeaderFlagNone;
    std::uint64_t activeFooterOffset = 0;
    std::uint64_t activeFooterSize = kFooterBytes;
    std::uint64_t generation = 1;
    std::uint64_t sessionUuidLo = 0;
    std::uint64_t sessionUuidHi = 0;
    std::uint32_t reserved = 0;
    std::uint32_t headerCrc32 = 0;
};

struct CommitFooterV2 {
    std::uint64_t generation = 1;
    std::uint64_t blobTableOffset = 0;
    std::uint32_t blobTableCompSize = 0;
    std::uint32_t blobCount = 0;
    std::uint64_t manifestOffset = 0;
    std::uint32_t manifestCompSize = 0;
    std::uint32_t manifestRawSize = 0;
    std::uint64_t livePayloadBytes = 0;
    std::uint32_t previewBlobIndex = 0xFFFFFFFFU;
    std::uint32_t footerCrc32 = 0;
};

struct BlobIndexEntryV2 {
    std::uint64_t offset = 0;
    std::uint32_t compressedSize = 0;
    std::uint32_t uncompressedSize = 0;
    std::uint32_t payloadCrc32 = 0;
    std::uint8_t blobKind = 0;
    std::uint8_t codec = 0;
    std::uint8_t flags = 0;
    std::uint8_t reserved = 0;
    std::uint64_t contentHash64 = 0;
};

struct TileMapRecordV2 {
    std::int32_t tx = 0;
    std::int32_t ty = 0;
    std::uint32_t blobIndex = 0;
};

inline void putU16(std::uint8_t* p, std::uint16_t v) noexcept
{
    p[0] = static_cast<std::uint8_t>(v & 0xFFU);
    p[1] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
}

inline void putU32(std::uint8_t* p, std::uint32_t v) noexcept
{
    p[0] = static_cast<std::uint8_t>(v & 0xFFU);
    p[1] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
    p[2] = static_cast<std::uint8_t>((v >> 16U) & 0xFFU);
    p[3] = static_cast<std::uint8_t>((v >> 24U) & 0xFFU);
}

inline void putU64(std::uint8_t* p, std::uint64_t v) noexcept
{
    for (int i = 0; i < 8; ++i) {
        p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFU);
    }
}

inline std::uint16_t getU16(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8U);
}

inline std::uint32_t getU32(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0])
        | (static_cast<std::uint32_t>(p[1]) << 8U)
        | (static_cast<std::uint32_t>(p[2]) << 16U)
        | (static_cast<std::uint32_t>(p[3]) << 24U);
}

inline std::uint64_t getU64(const std::uint8_t* p) noexcept
{
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<std::uint64_t>(p[i]) << (i * 8);
    }
    return v;
}

inline std::array<std::uint8_t, kHeaderBytes> serializeHeaderWithMagic(
    const FileHeaderV2& h,
    const std::array<std::uint8_t, 8>& magic) noexcept
{
    std::array<std::uint8_t, kHeaderBytes> buf{};
    std::memcpy(buf.data(), magic.data(), 8);
    putU16(buf.data() + 8, h.formatMajor);
    putU16(buf.data() + 10, h.formatMinor);
    putU32(buf.data() + 12, h.headerFlags);
    putU64(buf.data() + 16, h.activeFooterOffset);
    putU64(buf.data() + 24, h.activeFooterSize);
    putU64(buf.data() + 32, h.generation);
    putU64(buf.data() + 40, h.sessionUuidLo);
    putU64(buf.data() + 48, h.sessionUuidHi);
    putU32(buf.data() + 56, h.reserved);
    const std::uint32_t crc = crc32Ieee(buf.data(), 60);
    putU32(buf.data() + 60, crc);
    return buf;
}

inline std::array<std::uint8_t, kHeaderBytes> serializeHeader(const FileHeaderV2& h) noexcept
{
    return serializeHeaderWithMagic(h, kHeaderMagic);
}

inline bool deserializeHeaderWithMagic(
    const std::uint8_t* buf,
    std::size_t size,
    FileHeaderV2& out,
    const std::array<std::uint8_t, 8>& expectedMagic) noexcept
{
    if (!buf || size < kHeaderBytes) {
        return false;
    }
    if (std::memcmp(buf, expectedMagic.data(), 8) != 0) {
        return false;
    }
    const std::uint32_t storedCrc = getU32(buf + 60);
    const std::uint32_t actualCrc = crc32Ieee(buf, 60);
    if (storedCrc != actualCrc) {
        return false;
    }
    out.formatMajor = getU16(buf + 8);
    out.formatMinor = getU16(buf + 10);
    out.headerFlags = getU32(buf + 12);
    out.activeFooterOffset = getU64(buf + 16);
    out.activeFooterSize = getU64(buf + 24);
    out.generation = getU64(buf + 32);
    out.sessionUuidLo = getU64(buf + 40);
    out.sessionUuidHi = getU64(buf + 48);
    out.reserved = getU32(buf + 56);
    out.headerCrc32 = storedCrc;
    return out.formatMajor == kFormatMajor;
}

inline bool deserializeHeader(const std::uint8_t* buf, std::size_t size, FileHeaderV2& out) noexcept
{
    return deserializeHeaderWithMagic(buf, size, out, kHeaderMagic);
}

inline std::array<std::uint8_t, kFooterBytes> serializeFooter(const CommitFooterV2& f) noexcept
{
    std::array<std::uint8_t, kFooterBytes> buf{};
    std::memcpy(buf.data(), kFooterMagic.data(), 8);
    putU64(buf.data() + 8, f.generation);
    putU64(buf.data() + 16, f.blobTableOffset);
    putU32(buf.data() + 24, f.blobTableCompSize);
    putU32(buf.data() + 28, f.blobCount);
    putU64(buf.data() + 32, f.manifestOffset);
    putU32(buf.data() + 40, f.manifestCompSize);
    putU32(buf.data() + 44, f.manifestRawSize);
    putU64(buf.data() + 48, f.livePayloadBytes);
    putU32(buf.data() + 56, f.previewBlobIndex);
    const std::uint32_t crc = crc32Ieee(buf.data(), 60);
    putU32(buf.data() + 60, crc);
    return buf;
}

inline bool deserializeFooter(const std::uint8_t* buf, std::size_t size, CommitFooterV2& out) noexcept
{
    if (!buf || size < kFooterBytes) {
        return false;
    }
    if (std::memcmp(buf, kFooterMagic.data(), 8) != 0) {
        return false;
    }
    const std::uint32_t storedCrc = getU32(buf + 60);
    const std::uint32_t actualCrc = crc32Ieee(buf, 60);
    if (storedCrc != actualCrc) {
        return false;
    }
    out.generation = getU64(buf + 8);
    out.blobTableOffset = getU64(buf + 16);
    out.blobTableCompSize = getU32(buf + 24);
    out.blobCount = getU32(buf + 28);
    out.manifestOffset = getU64(buf + 32);
    out.manifestCompSize = getU32(buf + 40);
    out.manifestRawSize = getU32(buf + 44);
    out.livePayloadBytes = getU64(buf + 48);
    out.previewBlobIndex = getU32(buf + 56);
    out.footerCrc32 = storedCrc;
    return true;
}

inline void serializeBlobEntry(const BlobIndexEntryV2& e, std::uint8_t* dst) noexcept
{
    putU64(dst + 0, e.offset);
    putU32(dst + 8, e.compressedSize);
    putU32(dst + 12, e.uncompressedSize);
    putU32(dst + 16, e.payloadCrc32);
    dst[20] = e.blobKind;
    dst[21] = e.codec;
    dst[22] = e.flags;
    dst[23] = e.reserved;
    putU64(dst + 24, e.contentHash64);
}

inline BlobIndexEntryV2 deserializeBlobEntry(const std::uint8_t* src) noexcept
{
    BlobIndexEntryV2 e;
    e.offset = getU64(src + 0);
    e.compressedSize = getU32(src + 8);
    e.uncompressedSize = getU32(src + 12);
    e.payloadCrc32 = getU32(src + 16);
    e.blobKind = src[20];
    e.codec = src[21];
    e.flags = src[22];
    e.reserved = src[23];
    e.contentHash64 = getU64(src + 24);
    return e;
}

inline void serializeTileMapRecord(const TileMapRecordV2& r, std::uint8_t* dst) noexcept
{
    putU32(dst + 0, static_cast<std::uint32_t>(r.tx));
    putU32(dst + 4, static_cast<std::uint32_t>(r.ty));
    putU32(dst + 8, r.blobIndex);
}

inline TileMapRecordV2 deserializeTileMapRecord(const std::uint8_t* src) noexcept
{
    TileMapRecordV2 r;
    r.tx = static_cast<std::int32_t>(getU32(src + 0));
    r.ty = static_cast<std::int32_t>(getU32(src + 4));
    r.blobIndex = getU32(src + 8);
    return r;
}

} // namespace format_v2

} // namespace yh::io
