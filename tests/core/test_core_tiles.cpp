#include "algo/BlendOps.h"
#include "core/ColorTypes.h"
#include "core/PaintDevice.h"

#include <QtTest>

class TestCoreTiles : public QObject {
    Q_OBJECT

private slots:
    void sparseAllocationAndCowIsolation();
    void rectBlockReadWriteAndSparseSkip();
    void colorRoundtripAndHexParsing();
    void premulNormalBlendBasic();
};

void TestCoreTiles::sparseAllocationAndCowIsolation()
{
    yh::core::PaintDevice dev(yh::core::PixelFormat::Rgba8Premul);
    QCOMPARE(dev.allocatedTileCount(), static_cast<std::size_t>(0));
    QVERIFY(dev.tileForRead({0, 0}) == nullptr);

    auto t0 = dev.tileForWrite({2, 3});
    QVERIFY(t0 != nullptr);
    t0->data()[0] = 200;
    QCOMPARE(dev.allocatedTileCount(), static_cast<std::size_t>(1));

    // O(N_tiles) 浅拷贝：未写入前共享同一块 Tile 内存
    auto cloned = dev.cloneShallow();
    QCOMPARE(cloned->allocatedTileCount(), static_cast<std::size_t>(1));
    QCOMPARE(cloned->tileForRead({2, 3}).get(), dev.tileForRead({2, 3}).get());

    // 写入克隆副本时触发 COW，原始设备保持不变
    auto clonedTile = cloned->tileForWrite({2, 3});
    QVERIFY(clonedTile.get() != dev.tileForRead({2, 3}).get());
    clonedTile->data()[0] = 42;
    QCOMPARE(dev.tileForRead({2, 3})->data()[0], static_cast<std::uint8_t>(200));
    QCOMPARE(cloned->tileForRead({2, 3})->data()[0], static_cast<std::uint8_t>(42));
}

void TestCoreTiles::rectBlockReadWriteAndSparseSkip()
{
    yh::core::PaintDevice dev(yh::core::PixelFormat::Rgba8Premul);

    // 140x140 区域横跨 3x3 个 64x64 分块
    constexpr int w = 140;
    constexpr int h = 140;
    std::vector<std::uint8_t> src(w * h * 4, 0);
    // 仅在左上角 (10,10)-(40,40) 写入非零像素，其余分块应保持稀疏未分配
    for (int y = 10; y < 40; ++y) {
        for (int x = 10; x < 40; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4;
            src[idx + 0] = 180;
            src[idx + 1] = 90;
            src[idx + 2] = 45;
            src[idx + 3] = 255;
        }
    }

    dev.copyFromPixels(w, h, src.data(), w * 4);
    QCOMPARE(dev.allocatedTileCount(), static_cast<std::size_t>(1));

    std::vector<std::uint8_t> readBack(w * h * 4, 0);
    dev.readRect(QRect(0, 0, w, h), readBack.data(), w * 4);
    QCOMPARE(readBack, src);

    // 缩略图采样
    std::vector<std::uint8_t> thumb(14 * 14 * 4, 0);
    dev.renderThumbnailRgba8(QRect(0, 0, w, h), 14, 14, thumb.data(), 14 * 4);
    const std::size_t sampleIdx = (2U * 14U + 2U) * 4U; // 对应原图约 (25, 25)
    QCOMPARE(thumb[sampleIdx + 0], static_cast<std::uint8_t>(180));
    QCOMPARE(thumb[sampleIdx + 3], static_cast<std::uint8_t>(255));
}

void TestCoreTiles::colorRoundtripAndHexParsing()
{
    yh::core::Rgba8 parsed;
    QVERIFY(yh::core::hexToRgba8(QStringLiteral("#B02E1C"), parsed));
    QCOMPARE(parsed.r, static_cast<std::uint8_t>(0xB0));
    QCOMPARE(parsed.g, static_cast<std::uint8_t>(0x2E));
    QCOMPARE(parsed.b, static_cast<std::uint8_t>(0x1C));
    QCOMPARE(yh::core::rgba8ToHex(parsed), QStringLiteral("#B02E1C"));

    const yh::core::HsvColor hsv = yh::core::rgba8ToHsv(parsed);
    const yh::core::Rgba8 back = yh::core::hsvToRgba8(hsv);
    QVERIFY(qAbs(int(back.r) - int(parsed.r)) <= 1);
    QVERIFY(qAbs(int(back.g) - int(parsed.g)) <= 1);
    QVERIFY(qAbs(int(back.b) - int(parsed.b)) <= 1);
}

void TestCoreTiles::premulNormalBlendBasic()
{
    std::uint8_t dst[4] = {0, 0, 255, 255};
    std::uint8_t src[4] = {255, 0, 0, 255};
    yh::algo::blendRgba8PremulRow(dst, src, 1, 0.5f, yh::algo::BlendMode::Normal);
    QVERIFY(qAbs(int(dst[0]) - 128) <= 1);
    QCOMPARE(dst[1], static_cast<std::uint8_t>(0));
    QVERIFY(qAbs(int(dst[2]) - 128) <= 1);
    QCOMPARE(dst[3], static_cast<std::uint8_t>(255));
}

QTEST_MAIN(TestCoreTiles)
#include "test_core_tiles.moc"
