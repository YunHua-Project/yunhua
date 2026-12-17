#pragma once

#include "core/Tile.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace yh::io {

enum class TileCodec : std::uint8_t {
    Raw = 0,            // 未压缩原始字节（或去 Alpha 后的纯 RGB 平面）
    Solid = 1,          // 单色块（RGBA8 仅 4 字节 / Alpha8 仅 1 字节）
    Lz4Raw = 2,         // 原始字节直接 LZ4 块压缩（适合 LUT / 元数据 / TileMap）
    Lz4PlanarDelta = 3, // 分通道平面化 + 水平差分预测 + LZ4 块压缩（书画图像极速高压缩比）
};

enum TileBlobFlags : std::uint8_t {
    kTileFlagNone = 0,
    kTileFlagFullyOpaque = 1u << 0, // Rgba8Premul 全部像素 Alpha == 255，载荷省去 Alpha 通道 (-25% 体积)
};

struct EncodedTileBlob {
    TileCodec codec = TileCodec::Raw;
    std::uint8_t flags = kTileFlagNone;
    std::uint32_t uncompressedSize = 0;
    std::uint32_t payloadCrc32 = 0;
    std::uint64_t contentHash64 = 0;
    std::vector<std::uint8_t> payload;
};

// IEEE 802.3 CRC32（用于文件头、提交尾与每个分块数据完整性校验）
std::uint32_t crc32Ieee(const std::uint8_t* data, std::size_t size, std::uint32_t seed = 0) noexcept;

// 快速 64-bit 内容指纹
std::uint64_t hash64Content(const std::uint8_t* data, std::size_t size) noexcept;

// 标准 LZ4 Block 格式压缩/解压（零外部依赖、严格边界检查、单核 600+ MB/s 压缩 / 3+ GB/s 解压）
std::size_t lz4CompressBound(std::size_t srcSize) noexcept;
std::size_t lz4CompressBlock(
    const std::uint8_t* src,
    std::size_t srcSize,
    std::uint8_t* dst,
    std::size_t dstCapacity) noexcept;
bool lz4DecompressBlock(
    const std::uint8_t* src,
    std::size_t srcSize,
    std::uint8_t* dst,
    std::size_t expectedDstSize) noexcept;

// 将任意字节缓冲压缩为 LZ4 字节流（返回 false 表示不可压缩，调用方可回退 Raw）
bool compressBufferLz4(
    const std::uint8_t* src,
    std::size_t srcSize,
    std::vector<std::uint8_t>& outCompressed);

// 编码单个 64x64 Tile（自动识别纯色块、全不透明跳过 Alpha、分通道水平差分 + LZ4、噪声回退 Raw）
EncodedTileBlob encodeTilePayload(const core::Tile& tile);

// 解码单个 64x64 Tile 并自动恢复 isFullyOpaque 标记
bool decodeTilePayload(
    const std::uint8_t* payload,
    std::size_t payloadSize,
    TileCodec codec,
    std::uint8_t flags,
    core::PixelFormat format,
    core::Tile& outTile);

} // namespace yh::io
