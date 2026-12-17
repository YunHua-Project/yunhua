#include "io/FastTileCodec.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace yh::io {

namespace {

const std::array<std::uint32_t, 256>& crc32Table() noexcept
{
    static const std::array<std::uint32_t, 256> table = []() {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) {
                c = (c & 1U) ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
            }
            t[i] = c;
        }
        return t;
    }();
    return table;
}

inline std::uint32_t readU32Le(const std::uint8_t* p) noexcept
{
    std::uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline std::uint64_t readU64Le(const std::uint8_t* p) noexcept
{
    std::uint64_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline void writeU16Le(std::uint8_t* p, std::uint16_t v) noexcept
{
    p[0] = static_cast<std::uint8_t>(v & 0xFFU);
    p[1] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
}

inline std::uint16_t readU16Le(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8U);
}

inline std::uint32_t hash4(std::uint32_t v, int hashBits) noexcept
{
    return (v * 2654435761U) >> (32 - hashBits);
}

bool emitLengthBytes(std::uint8_t*& op, std::uint8_t* dstEnd, std::size_t rem) noexcept
{
    while (rem >= 255) {
        if (op >= dstEnd) {
            return false;
        }
        *op++ = 255;
        rem -= 255;
    }
    if (op >= dstEnd) {
        return false;
    }
    *op++ = static_cast<std::uint8_t>(rem);
    return true;
}

} // namespace

std::uint32_t crc32Ieee(const std::uint8_t* data, std::size_t size, std::uint32_t seed) noexcept
{
    if (!data || size == 0) {
        return seed;
    }
    const auto& tbl = crc32Table();
    std::uint32_t crc = ~seed;
    for (std::size_t i = 0; i < size; ++i) {
        crc = tbl[(crc ^ data[i]) & 0xFFU] ^ (crc >> 8U);
    }
    return ~crc;
}

std::uint64_t hash64Content(const std::uint8_t* data, std::size_t size) noexcept
{
    constexpr std::uint64_t kPrime = 0x9E3779B185EBCA87ULL;
    std::uint64_t h = 0xCBF29CE484222325ULL ^ (static_cast<std::uint64_t>(size) * kPrime);
    if (!data || size == 0) {
        return h;
    }
    std::size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        std::uint64_t w = readU64Le(data + i);
        w *= 0xBF58476D1CE4E5B9ULL;
        w ^= (w >> 31);
        h ^= w;
        h = (h << 27) | (h >> 37);
        h = h * 5ULL + 0x52DCE729ULL;
    }
    for (; i < size; ++i) {
        h ^= static_cast<std::uint64_t>(data[i]);
        h *= 0x100000001B3ULL;
    }
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDULL;
    h ^= h >> 33;
    h *= 0xC4CEB9FE1A85EC53ULL;
    h ^= h >> 33;
    return h;
}

std::size_t lz4CompressBound(std::size_t srcSize) noexcept
{
    return srcSize + (srcSize / 255U) + 16U;
}

std::size_t lz4CompressBlock(
    const std::uint8_t* src,
    std::size_t srcSize,
    std::uint8_t* dst,
    std::size_t dstCapacity) noexcept
{
    if (!dst || dstCapacity == 0) {
        return 0;
    }
    if (!src || srcSize == 0) {
        return 0;
    }

    constexpr std::size_t kMinMatch = 4;
    constexpr std::size_t kLastLiterals = 5;
    constexpr std::size_t kMfLimit = 12;
    constexpr std::size_t kMaxDistance = 65535;
    constexpr int kHashBits = 13; // 8192 * 4B = 32 KB，完全驻留 L1/L2 缓存
    constexpr std::size_t kHashSize = 1U << kHashBits;

    std::uint8_t* op = dst;
    std::uint8_t* const dstEnd = dst + dstCapacity;
    const std::uint8_t* const srcEnd = src + srcSize;

    const std::uint8_t* anchor = src;

    if (srcSize > kMfLimit) {
        std::array<std::uint32_t, kHashSize> hashTable{};
        const std::uint8_t* const mfLimit = srcEnd - kMfLimit;
        const std::uint8_t* const matchLimit = srcEnd - kLastLiterals;
        const std::uint8_t* ip = src + 1;

        hashTable[hash4(readU32Le(src), kHashBits)] = 1U; // 存 offset+1，0 代表空槽

        while (ip <= mfLimit) {
            const std::uint8_t* match = nullptr;
            std::size_t searchMisses = 0;

            for (;;) {
                const std::uint32_t curVal = readU32Le(ip);
                const std::uint32_t h = hash4(curVal, kHashBits);
                const std::uint32_t prevPlus1 = hashTable[h];
                hashTable[h] = static_cast<std::uint32_t>(ip - src) + 1U;

                if (prevPlus1 != 0U) {
                    const std::uint8_t* cand = src + (prevPlus1 - 1U);
                    const std::size_t dist = static_cast<std::size_t>(ip - cand);
                    if (dist > 0 && dist <= kMaxDistance && readU32Le(cand) == curVal) {
                        match = cand;
                        break;
                    }
                }

                ++searchMisses;
                const std::size_t step = 1U + (searchMisses >> 6U);
                ip += step;
                if (ip > mfLimit) {
                    break;
                }
            }

            if (!match) {
                break;
            }

            // 尽量向前扩展匹配（回退至 anchor 之前不得越界）
            while (ip > anchor && match > src && ip[-1] == match[-1]) {
                --ip;
                --match;
            }

            // 向后快速扩展匹配长度（8 字节批量比对）
            const std::uint8_t* mIp = ip + kMinMatch;
            const std::uint8_t* mRef = match + kMinMatch;
            while (mIp + 8 <= matchLimit && readU64Le(mIp) == readU64Le(mRef)) {
                mIp += 8;
                mRef += 8;
            }
            while (mIp < matchLimit && *mIp == *mRef) {
                ++mIp;
                ++mRef;
            }

            const std::size_t litLen = static_cast<std::size_t>(ip - anchor);
            const std::size_t matchLen = static_cast<std::size_t>(mIp - ip);
            const std::size_t matchExtra = matchLen - kMinMatch;
            const std::uint16_t offset = static_cast<std::uint16_t>(ip - match);

            if (op >= dstEnd) {
                return 0;
            }
            std::uint8_t* const tokenPtr = op++;
            const std::uint8_t litNibble = static_cast<std::uint8_t>(std::min<std::size_t>(litLen, 15U));
            const std::uint8_t matchNibble = static_cast<std::uint8_t>(std::min<std::size_t>(matchExtra, 15U));
            *tokenPtr = static_cast<std::uint8_t>((litNibble << 4U) | matchNibble);

            if (litLen >= 15U) {
                if (!emitLengthBytes(op, dstEnd, litLen - 15U)) {
                    return 0;
                }
            }
            if (static_cast<std::size_t>(dstEnd - op) < litLen + 2U) {
                return 0;
            }
            if (litLen > 0) {
                std::memcpy(op, anchor, litLen);
                op += litLen;
            }

            writeU16Le(op, offset);
            op += 2;

            if (matchExtra >= 15U) {
                if (!emitLengthBytes(op, dstEnd, matchExtra - 15U)) {
                    return 0;
                }
            }

            ip = mIp;
            anchor = ip;
            if (ip <= mfLimit) {
                hashTable[hash4(readU32Le(ip - 2), kHashBits)] = static_cast<std::uint32_t>((ip - 2) - src) + 1U;
            }
        }
    }

    // 尾部未匹配字面量（允许为 0 仅在 srcSize == 0；此处 lastLitLen >= 1）
    const std::size_t lastLitLen = static_cast<std::size_t>(srcEnd - anchor);
    if (op >= dstEnd) {
        return 0;
    }
    const std::uint8_t lastNibble = static_cast<std::uint8_t>(std::min<std::size_t>(lastLitLen, 15U));
    *op++ = static_cast<std::uint8_t>(lastNibble << 4U);
    if (lastLitLen >= 15U) {
        if (!emitLengthBytes(op, dstEnd, lastLitLen - 15U)) {
            return 0;
        }
    }
    if (static_cast<std::size_t>(dstEnd - op) < lastLitLen) {
        return 0;
    }
    if (lastLitLen > 0) {
        std::memcpy(op, anchor, lastLitLen);
        op += lastLitLen;
    }

    return static_cast<std::size_t>(op - dst);
}

bool lz4DecompressBlock(
    const std::uint8_t* src,
    std::size_t srcSize,
    std::uint8_t* dst,
    std::size_t expectedDstSize) noexcept
{
    if (expectedDstSize == 0) {
        return srcSize == 0;
    }
    if (!src || srcSize == 0 || !dst) {
        return false;
    }

    const std::uint8_t* ip = src;
    const std::uint8_t* const srcEnd = src + srcSize;
    std::uint8_t* op = dst;
    std::uint8_t* const dstEnd = dst + expectedDstSize;

    while (ip < srcEnd) {
        const std::uint8_t token = *ip++;
        std::size_t litLen = static_cast<std::size_t>(token >> 4U);
        if (litLen == 15U) {
            std::uint8_t s = 0;
            do {
                if (ip >= srcEnd) {
                    return false;
                }
                s = *ip++;
                if (litLen > expectedDstSize) {
                    return false;
                }
                litLen += s;
            } while (s == 255U);
        }

        if (static_cast<std::size_t>(srcEnd - ip) < litLen
            || static_cast<std::size_t>(dstEnd - op) < litLen) {
            return false;
        }
        if (litLen > 0) {
            std::memcpy(op, ip, litLen);
            ip += litLen;
            op += litLen;
        }

        // LZ4 规范：块以最后一段字面量结束（无后续 offset）
        if (ip >= srcEnd) {
            break;
        }

        if (static_cast<std::size_t>(srcEnd - ip) < 2U) {
            return false;
        }
        const std::uint16_t offset = readU16Le(ip);
        ip += 2;
        if (offset == 0U || static_cast<std::size_t>(offset) > static_cast<std::size_t>(op - dst)) {
            return false;
        }

        std::size_t matchLen = static_cast<std::size_t>(token & 0x0FU) + 4U;
        if ((token & 0x0FU) == 15U) {
            std::uint8_t s = 0;
            do {
                if (ip >= srcEnd) {
                    return false;
                }
                s = *ip++;
                if (matchLen > expectedDstSize) {
                    return false;
                }
                matchLen += s;
            } while (s == 255U);
        }

        if (static_cast<std::size_t>(dstEnd - op) < matchLen) {
            return false;
        }

        const std::uint8_t* matchSrc = op - offset;
        if (offset >= matchLen) {
            std::memcpy(op, matchSrc, matchLen);
        } else if (offset == 1U) {
            std::memset(op, *matchSrc, matchLen);
        } else {
            for (std::size_t i = 0; i < matchLen; ++i) {
                op[i] = matchSrc[i];
            }
        }
        op += matchLen;
    }

    return op == dstEnd;
}

bool compressBufferLz4(
    const std::uint8_t* src,
    std::size_t srcSize,
    std::vector<std::uint8_t>& outCompressed)
{
    if (!src || srcSize == 0) {
        outCompressed.clear();
        return false;
    }
    outCompressed.resize(lz4CompressBound(srcSize));
    const std::size_t written = lz4CompressBlock(src, srcSize, outCompressed.data(), outCompressed.size());
    if (written == 0 || written >= srcSize) {
        outCompressed.clear();
        return false;
    }
    outCompressed.resize(written);
    return true;
}

EncodedTileBlob encodeTilePayload(const core::Tile& tile)
{
    EncodedTileBlob out;
    const std::uint8_t* data = tile.data();
    const std::size_t byteSize = tile.byteSize();
    out.uncompressedSize = static_cast<std::uint32_t>(byteSize);
    out.contentHash64 = hash64Content(data, byteSize);

    if (tile.format() == core::PixelFormat::Rgba8Premul) {
        constexpr std::size_t kPixels = static_cast<std::size_t>(core::kTilePixelCount);
        const std::uint32_t firstPx = readU32Le(data);

        // 1. 纯色块极速检测（全相等仅存 4 字节，压缩比 4096:1）
        bool isSolid = true;
        for (std::size_t i = 1; i < kPixels; ++i) {
            if (readU32Le(data + i * 4U) != firstPx) {
                isSolid = false;
                break;
            }
        }
        if (isSolid) {
            out.codec = TileCodec::Solid;
            out.flags = (data[3] == 255U) ? kTileFlagFullyOpaque : kTileFlagNone;
            out.payload.assign(data, data + 4U);
            out.payloadCrc32 = crc32Ieee(out.payload.data(), out.payload.size());
            return out;
        }

        // 2. 单趟扫描：分通道平面化 + 水平差分预测，同时精确检测是否全不透明 (Alpha == 255)
        std::array<std::uint8_t, kPixels * 4U> planarDelta{};
        std::uint8_t* pR = planarDelta.data();
        std::uint8_t* pG = pR + kPixels;
        std::uint8_t* pB = pG + kPixels;
        std::uint8_t* pA = pB + kPixels;

        std::uint8_t prevR = 0;
        std::uint8_t prevG = 0;
        std::uint8_t prevB = 0;
        std::uint8_t prevA = 0;
        std::uint8_t alphaAnd = 0xFFU;

        for (std::size_t i = 0; i < kPixels; ++i) {
            const std::uint8_t r = data[i * 4U + 0U];
            const std::uint8_t g = data[i * 4U + 1U];
            const std::uint8_t b = data[i * 4U + 2U];
            const std::uint8_t a = data[i * 4U + 3U];
            alphaAnd &= a;

            pR[i] = static_cast<std::uint8_t>(r - prevR);
            pG[i] = static_cast<std::uint8_t>(g - prevG);
            pB[i] = static_cast<std::uint8_t>(b - prevB);
            pA[i] = static_cast<std::uint8_t>(a - prevA);
            prevR = r;
            prevG = g;
            prevB = b;
            prevA = a;
        }

        const bool allOpaque = (alphaAnd == 0xFFU);
        const std::size_t activeRawBytes = allOpaque ? (kPixels * 3U) : (kPixels * 4U);
        out.flags = allOpaque ? kTileFlagFullyOpaque : kTileFlagNone;

        std::vector<std::uint8_t> compBuf(lz4CompressBound(activeRawBytes));
        const std::size_t compSize = lz4CompressBlock(
            planarDelta.data(), activeRawBytes, compBuf.data(), compBuf.size());

        if (compSize > 0 && compSize + 64U < activeRawBytes) {
            compBuf.resize(compSize);
            out.codec = TileCodec::Lz4PlanarDelta;
            out.payload = std::move(compBuf);
        } else if (allOpaque) {
            // 即便极高噪声不可压缩，也省去 Alpha 通道 (-25% 磁盘体积)
            out.codec = TileCodec::Raw;
            out.payload.resize(kPixels * 3U);
            for (std::size_t i = 0; i < kPixels; ++i) {
                out.payload[i * 3U + 0U] = data[i * 4U + 0U];
                out.payload[i * 3U + 1U] = data[i * 4U + 1U];
                out.payload[i * 3U + 2U] = data[i * 4U + 2U];
            }
        } else {
            out.codec = TileCodec::Raw;
            out.payload.assign(data, data + byteSize);
        }

        out.payloadCrc32 = crc32Ieee(out.payload.data(), out.payload.size());
        return out;
    }

    // Alpha8 分块（选区蒙版等）
    constexpr std::size_t kPixels = static_cast<std::size_t>(core::kTilePixelCount);
    const std::uint8_t firstA = data[0];
    bool isSolid = true;
    for (std::size_t i = 1; i < kPixels; ++i) {
        if (data[i] != firstA) {
            isSolid = false;
            break;
        }
    }
    if (isSolid) {
        out.codec = TileCodec::Solid;
        out.flags = (firstA == 255U) ? kTileFlagFullyOpaque : kTileFlagNone;
        out.payload.assign(1U, firstA);
        out.payloadCrc32 = crc32Ieee(out.payload.data(), out.payload.size());
        return out;
    }

    std::array<std::uint8_t, kPixels> deltaBuf{};
    std::uint8_t prev = 0;
    for (std::size_t i = 0; i < kPixels; ++i) {
        deltaBuf[i] = static_cast<std::uint8_t>(data[i] - prev);
        prev = data[i];
    }

    std::vector<std::uint8_t> compBuf(lz4CompressBound(kPixels));
    const std::size_t compSize = lz4CompressBlock(deltaBuf.data(), kPixels, compBuf.data(), compBuf.size());
    if (compSize > 0 && compSize + 32U < kPixels) {
        compBuf.resize(compSize);
        out.codec = TileCodec::Lz4PlanarDelta;
        out.payload = std::move(compBuf);
    } else {
        out.codec = TileCodec::Raw;
        out.payload.assign(data, data + kPixels);
    }
    out.payloadCrc32 = crc32Ieee(out.payload.data(), out.payload.size());
    return out;
}

bool decodeTilePayload(
    const std::uint8_t* payload,
    std::size_t payloadSize,
    TileCodec codec,
    std::uint8_t flags,
    core::PixelFormat format,
    core::Tile& outTile)
{
    if (!payload || payloadSize == 0 || outTile.format() != format) {
        return false;
    }

    constexpr std::size_t kPixels = static_cast<std::size_t>(core::kTilePixelCount);
    std::uint8_t* dst = outTile.data();
    const bool opaqueFlag = (flags & kTileFlagFullyOpaque) != 0;

    if (format == core::PixelFormat::Rgba8Premul) {
        switch (codec) {
        case TileCodec::Solid: {
            if (payloadSize != 4U) {
                return false;
            }
            const std::uint32_t px = readU32Le(payload);
            for (std::size_t i = 0; i < kPixels; ++i) {
                std::memcpy(dst + i * 4U, &px, 4U);
            }
            outTile.setFullyOpaque(payload[3] == 255U);
            return true;
        }
        case TileCodec::Raw: {
            if (opaqueFlag) {
                if (payloadSize != kPixels * 3U) {
                    return false;
                }
                for (std::size_t i = 0; i < kPixels; ++i) {
                    dst[i * 4U + 0U] = payload[i * 3U + 0U];
                    dst[i * 4U + 1U] = payload[i * 3U + 1U];
                    dst[i * 4U + 2U] = payload[i * 3U + 2U];
                    dst[i * 4U + 3U] = 255U;
                }
                outTile.setFullyOpaque(true);
                return true;
            }
            if (payloadSize != kPixels * 4U) {
                return false;
            }
            std::memcpy(dst, payload, kPixels * 4U);
            outTile.recomputeOpacityFlag();
            return true;
        }
        case TileCodec::Lz4Raw: {
            if (!lz4DecompressBlock(payload, payloadSize, dst, kPixels * 4U)) {
                return false;
            }
            outTile.recomputeOpacityFlag();
            return true;
        }
        case TileCodec::Lz4PlanarDelta: {
            const std::size_t activeRawBytes = opaqueFlag ? (kPixels * 3U) : (kPixels * 4U);
            std::array<std::uint8_t, kPixels * 4U> planarDelta{};
            if (!lz4DecompressBlock(payload, payloadSize, planarDelta.data(), activeRawBytes)) {
                return false;
            }
            const std::uint8_t* pR = planarDelta.data();
            const std::uint8_t* pG = pR + kPixels;
            const std::uint8_t* pB = pG + kPixels;
            const std::uint8_t* pA = pB + kPixels;

            std::uint8_t r = 0;
            std::uint8_t g = 0;
            std::uint8_t b = 0;
            std::uint8_t a = 0;

            if (opaqueFlag) {
                for (std::size_t i = 0; i < kPixels; ++i) {
                    r = static_cast<std::uint8_t>(r + pR[i]);
                    g = static_cast<std::uint8_t>(g + pG[i]);
                    b = static_cast<std::uint8_t>(b + pB[i]);
                    dst[i * 4U + 0U] = r;
                    dst[i * 4U + 1U] = g;
                    dst[i * 4U + 2U] = b;
                    dst[i * 4U + 3U] = 255U;
                }
                outTile.setFullyOpaque(true);
            } else {
                std::uint8_t alphaAnd = 0xFFU;
                for (std::size_t i = 0; i < kPixels; ++i) {
                    r = static_cast<std::uint8_t>(r + pR[i]);
                    g = static_cast<std::uint8_t>(g + pG[i]);
                    b = static_cast<std::uint8_t>(b + pB[i]);
                    a = static_cast<std::uint8_t>(a + pA[i]);
                    alphaAnd &= a;
                    dst[i * 4U + 0U] = r;
                    dst[i * 4U + 1U] = g;
                    dst[i * 4U + 2U] = b;
                    dst[i * 4U + 3U] = a;
                }
                outTile.setFullyOpaque(alphaAnd == 0xFFU);
            }
            return true;
        }
        }
        return false;
    }

    // Alpha8 解码
    switch (codec) {
    case TileCodec::Solid:
        if (payloadSize != 1U) {
            return false;
        }
        std::memset(dst, payload[0], kPixels);
        outTile.setFullyOpaque(payload[0] == 255U);
        return true;
    case TileCodec::Raw:
        if (payloadSize != kPixels) {
            return false;
        }
        std::memcpy(dst, payload, kPixels);
        outTile.setFullyOpaque(opaqueFlag);
        return true;
    case TileCodec::Lz4Raw:
        if (!lz4DecompressBlock(payload, payloadSize, dst, kPixels)) {
            return false;
        }
        outTile.setFullyOpaque(opaqueFlag);
        return true;
    case TileCodec::Lz4PlanarDelta: {
        std::array<std::uint8_t, kPixels> deltaBuf{};
        if (!lz4DecompressBlock(payload, payloadSize, deltaBuf.data(), kPixels)) {
            return false;
        }
        std::uint8_t acc = 0;
        std::uint8_t alphaAnd = 0xFFU;
        for (std::size_t i = 0; i < kPixels; ++i) {
            acc = static_cast<std::uint8_t>(acc + deltaBuf[i]);
            alphaAnd &= acc;
            dst[i] = acc;
        }
        outTile.setFullyOpaque(alphaAnd == 0xFFU);
        return true;
    }
    }
    return false;
}

} // namespace yh::io
