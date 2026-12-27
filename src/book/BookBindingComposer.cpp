#include "book/BookBindingComposer.h"

#include <QBrush>
#include <QColor>
#include <QCoreApplication>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygonF>
#include <QRadialGradient>
#include <QThread>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

static void initBookBindingTextureResources()
{
    Q_INIT_RESOURCE(book_binding_textures);
}

namespace yh::book {

namespace {

constexpr std::int64_t kMaxBindingCanvasPixels = 96LL * 1000LL * 1000LL;

struct PreparedLeaf {
    QImage image;
    int width = 0;
    int height = 0;
};

struct BindingMaterialLibrary {
    QImage deskWalnut;
    QImage silkLing;
    QImage brocadeIndigo;
    QImage woodRosewoodVert;
    QImage woodRosewoodHoriz;
    QImage xuanPaper;
    QImage palmLeaf;
};

QImage loadMaterialImage(const char* resourcePath)
{
    QImage img(QString::fromLatin1(resourcePath));
    if (img.isNull()) {
        return {};
    }
    if (img.format() != QImage::Format_RGBA8888_Premultiplied) {
        img = img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    }
    return img;
}

const BindingMaterialLibrary& materialLibrary()
{
    static BindingMaterialLibrary lib;
    static std::once_flag once;
    std::call_once(once, []() {
        initBookBindingTextureResources();
        lib.deskWalnut = loadMaterialImage(":/binding/textures/desk_walnut.jpg");
        lib.silkLing = loadMaterialImage(":/binding/textures/silk_ling.jpg");
        lib.brocadeIndigo = loadMaterialImage(":/binding/textures/brocade_indigo.jpg");
        lib.woodRosewoodVert = loadMaterialImage(":/binding/textures/wood_rosewood.jpg");
        if (!lib.woodRosewoodVert.isNull()) {
            QTransform rot;
            rot.rotate(90.0);
            lib.woodRosewoodHoriz = lib.woodRosewoodVert.transformed(rot, Qt::SmoothTransformation)
                                        .convertToFormat(QImage::Format_RGBA8888_Premultiplied);
        }
        lib.xuanPaper = loadMaterialImage(":/binding/textures/xuan_paper.jpg");
        lib.palmLeaf = loadMaterialImage(":/binding/textures/palm_leaf.jpg");
    });
    return lib;
}

inline bool isCancelled(const std::atomic<bool>* cancelFlag) noexcept
{
    return cancelFlag && cancelFlag->load(std::memory_order_acquire);
}

inline int roundInt(double v) noexcept
{
    return static_cast<int>(std::lround(v));
}

QColor hexColor(const char* hex, double opacity = 1.0)
{
    QColor c(QString::fromLatin1(hex));
    c.setAlphaF(static_cast<float>(std::clamp(opacity, 0.0, 1.0)));
    return c;
}

QBrush makeTexturedBrush(
    const QImage& tex,
    const QColor& fallback,
    double scale = 1.0,
    double offsetX = 0.0,
    double offsetY = 0.0)
{
    if (tex.isNull()) {
        return QBrush(fallback);
    }
    QBrush brush(tex);
    QTransform tf;
    tf.translate(offsetX, offsetY);
    tf.scale(scale, scale);
    brush.setTransform(tf);
    return brush;
}

void fillRectTextured(
    QPainter& p,
    const QRectF& rect,
    const QImage& tex,
    const QColor& fallback,
    double scale = 1.0,
    double offsetX = 0.0,
    double offsetY = 0.0)
{
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.fillRect(rect, makeTexturedBrush(tex, fallback, scale, offsetX, offsetY));
    p.restore();
}

void fillPathTextured(
    QPainter& p,
    const QPainterPath& path,
    const QImage& tex,
    const QColor& fallback,
    double scale = 1.0,
    double offsetX = 0.0,
    double offsetY = 0.0)
{
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.fillPath(path, makeTexturedBrush(tex, fallback, scale, offsetX, offsetY));
    p.restore();
}

// =========================================================================
// 快速可分离 3-pass Box Blur（高精度高斯近似）用于真实摄影级柔和投影与接触环境光遮蔽
// =========================================================================
void boxBlurHorizontal(
    const std::uint8_t* src,
    std::uint8_t* dst,
    int w,
    int h,
    int rad)
{
    if (rad <= 0 || w <= 1) {
        std::copy(src, src + static_cast<std::size_t>(w) * h, dst);
        return;
    }
    const int k = 2 * rad + 1;
    for (int y = 0; y < h; ++y) {
        const std::uint8_t* rowSrc = src + static_cast<std::size_t>(y) * w;
        std::uint8_t* rowDst = dst + static_cast<std::size_t>(y) * w;
        int sum = static_cast<int>(rowSrc[0]) * (rad + 1);
        for (int i = 1; i <= rad; ++i) {
            sum += static_cast<int>(rowSrc[std::min(i, w - 1)]);
        }
        for (int x = 0; x < w; ++x) {
            rowDst[x] = static_cast<std::uint8_t>((sum + rad) / k);
            const int addIdx = std::min(w - 1, x + rad + 1);
            const int subIdx = std::max(0, x - rad);
            sum += static_cast<int>(rowSrc[addIdx]) - static_cast<int>(rowSrc[subIdx]);
        }
    }
}

void boxBlurVertical(
    const std::uint8_t* src,
    std::uint8_t* dst,
    int w,
    int h,
    int rad)
{
    if (rad <= 0 || h <= 1) {
        std::copy(src, src + static_cast<std::size_t>(w) * h, dst);
        return;
    }
    const int k = 2 * rad + 1;
    const std::size_t stride = static_cast<std::size_t>(w);
    for (int x = 0; x < w; ++x) {
        int sum = static_cast<int>(src[x]) * (rad + 1);
        for (int i = 1; i <= rad; ++i) {
            sum += static_cast<int>(src[static_cast<std::size_t>(std::min(i, h - 1)) * stride + x]);
        }
        for (int y = 0; y < h; ++y) {
            dst[static_cast<std::size_t>(y) * stride + x] = static_cast<std::uint8_t>((sum + rad) / k);
            const int addIdx = std::min(h - 1, y + rad + 1);
            const int subIdx = std::max(0, y - rad);
            sum += static_cast<int>(src[static_cast<std::size_t>(addIdx) * stride + x])
                 - static_cast<int>(src[static_cast<std::size_t>(subIdx) * stride + x]);
        }
    }
}

void drawSoftDropShadow(
    QPainter& p,
    const QPainterPath& path,
    double dx,
    double dy,
    double blurRadius,
    double opacity,
    const QColor& shadowColor = QColor(14, 9, 5))
{
    const QRectF bounds = path.boundingRect();
    if (bounds.isEmpty() || opacity <= 0.001) {
        return;
    }

    int ds = (blurRadius >= 18.0) ? 4 : ((blurRadius >= 7.0) ? 2 : 1);
    const int pad = std::max(4, static_cast<int>(std::ceil(blurRadius * 2.2)));
    const QRectF srcRect = bounds.adjusted(-pad, -pad, pad, pad);

    auto computeDim = [&](int factor, int& sw, int& sh) {
        sw = std::max(2, static_cast<int>(std::ceil(srcRect.width() / static_cast<double>(factor))));
        sh = std::max(2, static_cast<int>(std::ceil(srcRect.height() / static_cast<double>(factor))));
    };
    int sw = 2;
    int sh = 2;
    computeDim(ds, sw, sh);
    while (static_cast<std::int64_t>(sw) * sh > 6LL * 1000LL * 1000LL && ds < 16) {
        ds *= 2;
        computeDim(ds, sw, sh);
    }

    QImage mask(sw, sh, QImage::Format_Alpha8);
    if (mask.isNull()) {
        return;
    }
    mask.fill(0);
    {
        QPainter mp(&mask);
        mp.setRenderHint(QPainter::Antialiasing, true);
        mp.scale(1.0 / static_cast<double>(ds), 1.0 / static_cast<double>(ds));
        mp.translate(-srcRect.topLeft());
        mp.setPen(Qt::NoPen);
        mp.setBrush(Qt::white);
        mp.drawPath(path);
    }

    const std::size_t count = static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh);
    std::vector<std::uint8_t> bufA(count);
    std::vector<std::uint8_t> bufB(count);
    for (int y = 0; y < sh; ++y) {
        const auto* row = mask.constScanLine(y);
        std::copy(row, row + sw, bufA.data() + static_cast<std::size_t>(y) * sw);
    }

    const int rad = std::max(1, roundInt((blurRadius / static_cast<double>(ds)) * 0.52));
    for (int pass = 0; pass < 3; ++pass) {
        boxBlurHorizontal(bufA.data(), bufB.data(), sw, sh, rad);
        boxBlurVertical(bufB.data(), bufA.data(), sw, sh, rad);
    }

    QImage shadowImg(sw, sh, QImage::Format_RGBA8888_Premultiplied);
    if (shadowImg.isNull()) {
        return;
    }
    const int sr = shadowColor.red();
    const int sg = shadowColor.green();
    const int sb = shadowColor.blue();
    const int op255 = std::clamp(roundInt(opacity * 255.0), 0, 255);

    for (int y = 0; y < sh; ++y) {
        const auto* aRow = bufA.data() + static_cast<std::size_t>(y) * sw;
        auto* dst = shadowImg.scanLine(y);
        for (int x = 0; x < sw; ++x) {
            const int a = (static_cast<int>(aRow[x]) * op255 + 127) / 255;
            dst[x * 4 + 0] = static_cast<std::uint8_t>((sr * a + 127) / 255);
            dst[x * 4 + 1] = static_cast<std::uint8_t>((sg * a + 127) / 255);
            dst[x * 4 + 2] = static_cast<std::uint8_t>((sb * a + 127) / 255);
            dst[x * 4 + 3] = static_cast<std::uint8_t>(a);
        }
    }

    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(srcRect.translated(dx, dy), shadowImg);
    p.restore();
}

// 双层博物馆棚拍柔和阴影（远距柔和漫射投影 + 近距紧贴接触环境光遮蔽）
void drawStudioShadow(QPainter& p, const QPainterPath& path, double elevation = 1.0)
{
    drawSoftDropShadow(
        p,
        path,
        4.0 * elevation,
        11.0 * elevation,
        22.0 * elevation,
        0.54,
        QColor(10, 6, 3));
    drawSoftDropShadow(
        p,
        path,
        1.2 * elevation,
        3.2 * elevation,
        5.5 * elevation,
        0.58,
        QColor(8, 5, 2));
}

void drawStudioShadowRect(QPainter& p, const QRectF& rect, double cornerRadius, double elevation = 1.0)
{
    QPainterPath path;
    path.addRoundedRect(rect, cornerRadius, cornerRadius);
    drawStudioShadow(p, path, elevation);
}

// 深色老胡桃木书案背景 + 博物馆展厅顶光漫反射与四角柔和暗角
void drawWalnutDeskBackdrop(QPainter& p, int canvasW, int canvasH, const BindingMaterialLibrary& mats)
{
    fillRectTextured(p, QRectF(0, 0, canvasW, canvasH), mats.deskWalnut, hexColor("#241d17"), 0.88, 17.0, 29.0);

    // 展厅上方暖光柔照（凸显中心文物，四角自然收暗）
    p.save();
    QRadialGradient spot(
        QPointF(canvasW * 0.50, canvasH * 0.44),
        std::hypot(static_cast<double>(canvasW), static_cast<double>(canvasH)) * 0.62);
    spot.setColorAt(0.0, QColor(255, 232, 198, 28));
    spot.setColorAt(0.45, QColor(240, 214, 178, 8));
    spot.setColorAt(0.78, QColor(12, 8, 5, 68));
    spot.setColorAt(1.0, QColor(6, 4, 2, 138));
    p.fillRect(0, 0, canvasW, canvasH, spot);
    p.restore();
}

// 3D 紫檀老红木圆柱杆件（纹理 + 柱面漫反射/高光/织物反光环境光）
void drawRealisticWoodCylinder(
    QPainter& p,
    const QRectF& rect,
    double cornerRadius,
    const BindingMaterialLibrary& mats,
    double texOffsetX = 0.0,
    double texOffsetY = 0.0,
    bool warmRightBounce = true)
{
    QPainterPath path;
    path.addRoundedRect(rect, cornerRadius, cornerRadius);

    p.save();
    p.setClipPath(path);
    fillRectTextured(p, rect, mats.woodRosewoodVert, hexColor("#4a2818"), 0.52, texOffsetX, texOffsetY);

    // 柱面主明暗
    QLinearGradient shade(rect.left(), 0, rect.right(), 0);
    shade.setColorAt(0.00, QColor(10, 4, 2, 168));
    shade.setColorAt(0.14, QColor(18, 8, 4, 72));
    shade.setColorAt(0.32, QColor(0, 0, 0, 0));
    shade.setColorAt(0.56, QColor(16, 7, 3, 40));
    shade.setColorAt(0.84, QColor(12, 5, 2, 152));
    shade.setColorAt(0.95, warmRightBounce ? QColor(36, 22, 12, 108) : QColor(10, 4, 2, 175));
    shade.setColorAt(1.00, QColor(8, 3, 1, 188));
    p.fillRect(rect, shade);

    // 柔润包浆木质高光带
    QLinearGradient spec(rect.left(), 0, rect.right(), 0);
    spec.setColorAt(0.18, QColor(255, 232, 200, 0));
    spec.setColorAt(0.33, QColor(255, 236, 205, 64));
    spec.setColorAt(0.46, QColor(255, 228, 190, 14));
    spec.setColorAt(0.62, QColor(255, 228, 190, 0));
    p.fillRect(rect, spec);

    // 顶部与底部轻微端面收暗
    QLinearGradient capShade(0, rect.top(), 0, rect.bottom());
    capShade.setColorAt(0.00, QColor(255, 236, 208, 30));
    capShade.setColorAt(0.03, QColor(0, 0, 0, 0));
    capShade.setColorAt(0.97, QColor(0, 0, 0, 0));
    capShade.setColorAt(1.00, QColor(8, 3, 1, 105));
    p.fillRect(rect, capShade);

    p.restore();
}

// 做旧青铜/古黄铜金属轴箍或轴帽
void drawAntiqueBrassCollar(QPainter& p, const QRectF& rect)
{
    p.save();
    // 金属箍底部微阴影刻槽
    p.fillRect(QRectF(rect.left(), rect.bottom(), rect.width(), 2.5), QColor(10, 5, 2, 115));
    p.fillRect(QRectF(rect.left(), rect.top() - 1.5, rect.width(), 1.5), QColor(10, 5, 2, 85));

    QLinearGradient metal(rect.left(), 0, rect.right(), 0);
    metal.setColorAt(0.00, hexColor("#3b2c17"));
    metal.setColorAt(0.18, hexColor("#7e6336"));
    metal.setColorAt(0.34, hexColor("#c9ab6e"));
    metal.setColorAt(0.45, hexColor("#9c7e47"));
    metal.setColorAt(0.72, hexColor("#5d4724"));
    metal.setColorAt(0.90, hexColor("#322411"));
    metal.setColorAt(1.00, hexColor("#24190c"));
    p.fillRect(rect, metal);

    // 顶部细微高光脊线
    p.fillRect(QRectF(rect.left(), rect.top(), rect.width(), 1.2), QColor(255, 240, 204, 88));
    p.restore();
}

// 在装裱页外沿叠加极细微物理贴纸接触边（完全不改变书页内部像素）
void drawMountedLeafEdge(QPainter& p, const QRectF& leafRect)
{
    p.save();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(58, 43, 26, 48), 1.0));
    p.drawRect(leafRect.adjusted(0.5, 0.5, -0.5, -0.5));
    p.restore();
}

QString resolveFontFamily(const QStringList& preferredNames, const QStringList& fileCandidates, const QString& fallback)
{
    const QStringList available = QFontDatabase::families();
    for (const QString& pref : preferredNames) {
        if (available.contains(pref, Qt::CaseInsensitive)) {
            return pref;
        }
    }
    for (const QString& path : fileCandidates) {
        if (!QFile::exists(path)) {
            continue;
        }
        const int id = QFontDatabase::addApplicationFont(path);
        if (id >= 0) {
            const QStringList fams = QFontDatabase::applicationFontFamilies(id);
            if (!fams.isEmpty()) {
                return fams.first();
            }
        }
    }
    return fallback;
}

QImage renderSingleGlyphMask(const QString& text, const QFont& font)
{
    constexpr int kSize = 128;
    QImage img(kSize, kSize, QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setFont(font);
    p.setPen(Qt::white);
    p.drawText(QRect(0, 0, kSize, kSize), Qt::AlignCenter, text);
    p.end();
    return img;
}

QImage tintGlyphMask(const QImage& alphaMask, const QColor& color)
{
    if (alphaMask.isNull()) {
        return {};
    }
    QImage out(alphaMask.size(), QImage::Format_RGBA8888_Premultiplied);
    const int r = color.red();
    const int g = color.green();
    const int b = color.blue();
    const int aMul = color.alpha();

    for (int y = 0; y < alphaMask.height(); ++y) {
        const auto* src = alphaMask.constScanLine(y);
        auto* dst = out.scanLine(y);
        for (int x = 0; x < alphaMask.width(); ++x) {
            const int maskA = src[x * 4 + 3];
            const int a = (maskA * aMul + 127) / 255;
            dst[x * 4 + 0] = static_cast<std::uint8_t>((r * a + 127) / 255);
            dst[x * 4 + 1] = static_cast<std::uint8_t>((g * a + 127) / 255);
            dst[x * 4 + 2] = static_cast<std::uint8_t>((b * a + 127) / 255);
            dst[x * 4 + 3] = static_cast<std::uint8_t>(a);
        }
    }
    return out;
}

void drawKaiGlyph(
    QPainter& p,
    const BindingGlyphStamps* stamps,
    const QString& ch,
    const QRectF& box,
    const QColor& color,
    bool multiplyInk = true)
{
    if (!stamps) {
        return;
    }
    const auto it = stamps->kaiAlphaMasks.find(ch);
    if (it == stamps->kaiAlphaMasks.end() || it->second.isNull()) {
        return;
    }
    const QImage tinted = tintGlyphMask(it->second, color);
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (multiplyInk) {
        p.setCompositionMode(QPainter::CompositionMode_Multiply);
    }
    p.drawImage(box, tinted);
    p.restore();
}

void drawNumberLabel(
    QPainter& p,
    const BindingGlyphStamps* stamps,
    int number,
    const QRectF& box,
    const QColor& color,
    bool multiplyInk = true)
{
    if (!stamps) {
        return;
    }
    const QString s = QString::number(number);
    const int n = static_cast<int>(s.size());
    if (n <= 0) {
        return;
    }
    const double cellW = box.width() / static_cast<double>(n);
    const double side = std::min(cellW * 1.15, box.height());
    const double totalW = side * 0.72 * static_cast<double>(n);
    const double startX = box.center().x() - totalW * 0.5;

    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (multiplyInk) {
        p.setCompositionMode(QPainter::CompositionMode_Multiply);
    }
    for (int i = 0; i < n; ++i) {
        const QString d = s.mid(i, 1);
        const auto it = stamps->sansAlphaMasks.find(d);
        if (it == stamps->sansAlphaMasks.end() || it->second.isNull()) {
            continue;
        }
        const QImage tinted = tintGlyphMask(it->second, color);
        const QRectF r(
            startX + static_cast<double>(i) * side * 0.72 - side * 0.14,
            box.center().y() - side * 0.5,
            side,
            side);
        p.drawImage(r, tinted);
    }
    p.restore();
}

// 写实朱红印泥鉴藏印（正片叠底透出底层绫纹 + 细微石印斑驳感）
void drawRealisticCinnabarSeal(
    QPainter& p,
    const BindingGlyphStamps* stamps,
    const QRectF& sealRect)
{
    const int side = std::max(20, roundInt(sealRect.width()));
    QImage sealImg(side, side, QImage::Format_RGBA8888_Premultiplied);
    sealImg.fill(Qt::transparent);

    {
        QPainter sp(&sealImg);
        sp.setRenderHint(QPainter::Antialiasing, true);
        const QColor cinnabar(168, 36, 28, 224);
        sp.setBrush(Qt::NoBrush);
        sp.setPen(QPen(cinnabar, std::max(1.8, side * 0.078)));
        const double inset = std::max(1.5, side * 0.06);
        sp.drawRoundedRect(QRectF(inset, inset, side - inset * 2.0, side - inset * 2.0), 1.8, 1.8);
        drawKaiGlyph(
            sp,
            stamps,
            QStringLiteral("藏"),
            QRectF(side * 0.13, side * 0.13, side * 0.74, side * 0.74),
            cinnabar,
            false);
    }

    // 确定性细微印泥颗粒斑驳调制（模拟石刻印泥手工钤印肌理）
    for (int y = 0; y < side; ++y) {
        auto* row = sealImg.scanLine(y);
        for (int x = 0; x < side; ++x) {
            const int a = row[x * 4 + 3];
            if (a == 0) {
                continue;
            }
            const std::uint32_t h = static_cast<std::uint32_t>(x * 374761393U + y * 668265263U);
            const std::uint32_t mix = ((h ^ (h >> 13U)) * 1274126177U) >> 24U;
            // 约 8% 极细颗粒轻度减淡，模拟丝绫纹理吃墨不均
            const int factor = (mix < 20U) ? 138 : (mix < 64U ? 205 : 246);
            row[x * 4 + 0] = static_cast<std::uint8_t>((row[x * 4 + 0] * factor + 127) / 255);
            row[x * 4 + 1] = static_cast<std::uint8_t>((row[x * 4 + 1] * factor + 127) / 255);
            row[x * 4 + 2] = static_cast<std::uint8_t>((row[x * 4 + 2] * factor + 127) / 255);
            row[x * 4 + 3] = static_cast<std::uint8_t>((row[x * 4 + 3] * factor + 127) / 255);
        }
    }

    p.save();
    p.setCompositionMode(QPainter::CompositionMode_Multiply);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(sealRect, sealImg);
    p.restore();
}

// 写实竖排古宣纸题签（带纸边轻微浮影、双墨线与宣纸吸墨效果）
template <typename DrawContentFn>
void drawRealisticTitleSlip(
    QPainter& p,
    const QRectF& slipRect,
    const BindingMaterialLibrary& mats,
    double texOffset,
    DrawContentFn&& drawContent)
{
    QPainterPath slipPath;
    slipPath.addRoundedRect(slipRect, 1.2, 1.2);
    drawSoftDropShadow(p, slipPath, 1.2, 2.2, 4.5, 0.45, QColor(8, 10, 14));

    p.save();
    p.setClipPath(slipPath);
    fillRectTextured(p, slipRect, mats.xuanPaper, hexColor("#ede3cc"), 0.58, texOffset, texOffset * 1.3);

    // 纸签边缘自然泛黄做旧晕染
    QLinearGradient edgeTint(slipRect.left(), 0, slipRect.right(), 0);
    edgeTint.setColorAt(0.00, QColor(130, 102, 62, 44));
    edgeTint.setColorAt(0.14, QColor(130, 102, 62, 0));
    edgeTint.setColorAt(0.86, QColor(130, 102, 62, 0));
    edgeTint.setColorAt(1.00, QColor(115, 88, 52, 54));
    p.fillRect(slipRect, edgeTint);

    // 双线传统墨栏（正片叠底透出宣纸纤维）
    p.setCompositionMode(QPainter::CompositionMode_Multiply);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(84, 66, 44, 150), 1.1));
    p.drawRect(slipRect.adjusted(1.5, 1.5, -1.5, -1.5));
    p.setPen(QPen(QColor(112, 92, 64, 110), 0.8));
    p.drawRect(slipRect.adjusted(4.0, 4.0, -4.0, -4.0));
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);

    drawContent(p);
    p.restore();
}

// 写实宋锦包布硬书衣面板（真实靛蓝织锦纹理 + 包边立体斜棱 + 柔和暗金丝框）
void drawRealisticBrocadeCover(
    QPainter& p,
    const QRectF& rect,
    const BindingMaterialLibrary& mats,
    bool isRightCover,
    double texOffsetX = 0.0,
    double texOffsetY = 0.0)
{
    QPainterPath path;
    path.addRoundedRect(rect, 3.0, 3.0);

    p.save();
    p.setClipPath(path);
    fillRectTextured(p, rect, mats.brocadeIndigo, hexColor("#273547"), 0.48, texOffsetX, texOffsetY);

    // 织锦丝面微弧光泽
    QLinearGradient sheen(rect.left(), 0, rect.right(), 0);
    if (isRightCover) {
        sheen.setColorAt(0.00, QColor(8, 12, 18, 95));
        sheen.setColorAt(0.14, QColor(255, 246, 232, 18));
        sheen.setColorAt(0.42, QColor(255, 246, 232, 26));
        sheen.setColorAt(0.88, QColor(10, 14, 20, 46));
        sheen.setColorAt(1.00, QColor(6, 10, 14, 125));
    } else {
        sheen.setColorAt(0.00, QColor(6, 10, 14, 120));
        sheen.setColorAt(0.14, QColor(10, 14, 20, 42));
        sheen.setColorAt(0.58, QColor(255, 246, 232, 24));
        sheen.setColorAt(0.86, QColor(255, 246, 232, 14));
        sheen.setColorAt(1.00, QColor(8, 12, 18, 95));
    }
    p.fillRect(rect, sheen);

    // 上下包布边缘倒角明暗
    QLinearGradient edgeV(0, rect.top(), 0, rect.bottom());
    edgeV.setColorAt(0.00, QColor(255, 244, 224, 48));
    edgeV.setColorAt(0.025, QColor(0, 0, 0, 0));
    edgeV.setColorAt(0.97, QColor(0, 0, 0, 0));
    edgeV.setColorAt(1.00, QColor(6, 8, 12, 130));
    p.fillRect(rect, edgeV);

    // 内嵌暗金织线压痕边栏（柔和融入布纹）
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(178, 152, 104, 72), 1.1));
    p.drawRect(rect.adjusted(10.0, 10.0, -10.0, -10.0));
    p.setPen(QPen(QColor(12, 18, 26, 75), 1.0));
    p.drawRect(rect.adjusted(11.5, 11.5, -8.5, -8.5));
    p.restore();
}

// 写实堆叠多层古籍宣纸书口（模拟数十叶薄宣纸叠压切口与轻微层次起伏）
void drawRealisticPaperStackEdge(
    QPainter& p,
    const QPainterPath& clipPath,
    const QRectF& bounds,
    const BindingMaterialLibrary& mats,
    bool isRightSide,
    int sheetLines)
{
    p.save();
    p.setClipPath(clipPath);
    fillRectTextured(p, bounds, mats.xuanPaper, hexColor("#ddd0b4"), 0.55, bounds.left() * 0.3, bounds.top() * 0.2);

    // 纸堆整体立体明暗渐变（内侧亮，最外缘自然压暗）
    QLinearGradient stackGrad(bounds.left(), 0, bounds.right(), 0);
    if (isRightSide) {
        stackGrad.setColorAt(0.00, QColor(78, 60, 38, 68));
        stackGrad.setColorAt(0.22, QColor(92, 72, 46, 22));
        stackGrad.setColorAt(0.75, QColor(68, 52, 32, 62));
        stackGrad.setColorAt(1.00, QColor(36, 26, 14, 135));
    } else {
        stackGrad.setColorAt(0.00, QColor(36, 26, 14, 135));
        stackGrad.setColorAt(0.25, QColor(68, 52, 32, 62));
        stackGrad.setColorAt(0.78, QColor(92, 72, 46, 22));
        stackGrad.setColorAt(1.00, QColor(78, 60, 38, 68));
    }
    p.fillRect(bounds, stackGrad);

    // 上下端面轻微收暗
    QLinearGradient capV(0, bounds.top(), 0, bounds.bottom());
    capV.setColorAt(0.0, QColor(42, 30, 18, 92));
    capV.setColorAt(0.05, QColor(0, 0, 0, 0));
    capV.setColorAt(0.95, QColor(0, 0, 0, 0));
    capV.setColorAt(1.0, QColor(30, 20, 10, 118));
    p.fillRect(bounds, capV);

    // 多叶纸层细密纹路（略微错落不齐，拒绝机械等距黑线）
    const int n = std::max(4, sheetLines);
    const double step = bounds.width() / static_cast<double>(n + 1);
    for (int k = 1; k <= n; ++k) {
        const double jitter = std::sin(static_cast<double>(k) * 2.17) * 0.45;
        const double x = bounds.left() + step * static_cast<double>(k) + jitter;
        const int alphaDark = 52 + ((k * 19) % 42);
        p.setPen(QPen(QColor(82, 64, 42, alphaDark), 0.9));
        p.drawLine(QPointF(x, bounds.top() + 2.0), QPointF(x, bounds.bottom() - 2.0));
        p.setPen(QPen(QColor(255, 248, 232, 42), 0.7));
        p.drawLine(QPointF(x + (isRightSide ? -0.9 : 0.9), bounds.top() + 2.0),
                   QPointF(x + (isRightSide ? -0.9 : 0.9), bounds.bottom() - 2.0));
    }
    p.restore();
}

// 写实朱红双股编织丝绳（带投影 + 圆柱光影 + 斜纹绞股高光与沟槽）
void drawTwistedCrimsonCord(
    QPainter& p,
    double cx,
    double yTop,
    double yBot,
    double halfW)
{
    const QRectF cordRect(cx - halfW, yTop, halfW * 2.0, yBot - yTop);
    QPainterPath cordPath;
    cordPath.addRoundedRect(cordRect, halfW, halfW);

    // 丝绳投射在贝叶与木夹板上的柔和偏右投影
    drawSoftDropShadow(p, cordPath, 4.5, 4.0, 6.0, 0.56, QColor(14, 7, 5));

    p.save();
    p.setClipPath(cordPath);

    // 丝绳基色柱面光影（朱红染丝：左暖亮、右深暗）
    QLinearGradient body(cx - halfW, 0, cx + halfW, 0);
    body.setColorAt(0.00, hexColor("#421110"));
    body.setColorAt(0.24, hexColor("#9e2b25"));
    body.setColorAt(0.45, hexColor("#c44438"));
    body.setColorAt(0.74, hexColor("#7d1f1c"));
    body.setColorAt(1.00, hexColor("#360d0c"));
    p.fillRect(cordRect, body);

    // 斜向双股捻丝编织纹理（明暗交错的真实绞绳质感）
    const double pitch = std::max(5.5, halfW * 1.9);
    for (double y = yTop - pitch; y <= yBot + pitch; y += pitch) {
        // 股缝深暗沟槽
        p.setPen(QPen(QColor(34, 7, 6, 155), std::max(1.2, halfW * 0.32), Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(cx - halfW - 1.0, y + pitch * 0.35),
                   QPointF(cx + halfW + 1.0, y - pitch * 0.35));

        // 股脊丝绒柔光
        p.setPen(QPen(QColor(238, 136, 108, 118), std::max(1.1, halfW * 0.28), Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(cx - halfW * 0.72, y + pitch * 0.12),
                   QPointF(cx + halfW * 0.35, y - pitch * 0.24));
    }
    p.restore();
}

// 写实朱红丝绳盘结与散穗
void drawRealisticSilkKnot(QPainter& p, double cx, double cy, bool pointsUp)
{
    const double dir = pointsUp ? -1.0 : 1.0;

    // 散开的小丝穗须
    {
        QPainterPath tasselShadow;
        tasselShadow.addEllipse(QPointF(cx, cy + dir * 13.0), 11.0, 9.0);
        drawSoftDropShadow(p, tasselShadow, 3.0, 4.0, 5.0, 0.45, QColor(10, 4, 3));

        p.save();
        for (int k = -4; k <= 4; ++k) {
            const double ang = static_cast<double>(k) * 0.14;
            const double len = 14.0 + (std::abs(k) % 2) * 3.0;
            const double ex = cx + std::sin(ang) * len * 1.15;
            const double ey = cy + dir * (7.0 + std::cos(ang) * len);
            const QColor strandCol = (k % 2 == 0) ? hexColor("#a83029", 0.92) : hexColor("#7a1f1b", 0.88);
            p.setPen(QPen(strandCol, 1.35, Qt::SolidLine, Qt::RoundCap));
            QPainterPath strand;
            strand.moveTo(cx + static_cast<double>(k) * 0.9, cy + dir * 4.0);
            strand.quadTo(
                cx + static_cast<double>(k) * 2.2,
                cy + dir * (8.0 + len * 0.45),
                ex,
                ey);
            p.drawPath(strand);
        }
        p.restore();
    }

    // 绳结立体投影
    QPainterPath knotOutline;
    knotOutline.addEllipse(QPointF(cx, cy), 12.5, 7.8);
    drawSoftDropShadow(p, knotOutline, 3.5, 4.5, 6.0, 0.58, QColor(12, 5, 4));

    // 左右交叉绕圈 + 中央勒紧结心
    auto drawShadedLoop = [&](const QRectF& r, double rotDeg) {
        p.save();
        p.translate(r.center());
        p.rotate(rotDeg);
        const QRectF local(-r.width() * 0.5, -r.height() * 0.5, r.width(), r.height());
        QRadialGradient rg(QPointF(-r.width() * 0.18, -r.height() * 0.22), std::max(r.width(), r.height()) * 0.72);
        rg.setColorAt(0.0, hexColor("#cf4e40"));
        rg.setColorAt(0.45, hexColor("#9c2924"));
        rg.setColorAt(0.85, hexColor("#5d1614"));
        rg.setColorAt(1.0, hexColor("#360b0a"));
        p.setBrush(rg);
        p.setPen(QPen(QColor(38, 8, 7, 165), 1.0));
        p.drawEllipse(local);
        p.restore();
    };

    drawShadedLoop(QRectF(cx - 12.5, cy - 6.2, 14.0, 12.4), -14.0);
    drawShadedLoop(QRectF(cx - 1.5, cy - 6.2, 14.0, 12.4), 14.0);
    drawShadedLoop(QRectF(cx - 5.2, cy - 6.8, 10.4, 13.6), 4.0);
}

QImage extractPageAtSize(
    const BookBindingPageInput& page,
    int targetW,
    int targetH,
    const QColor& bgColor,
    const QImage* bgTexture = nullptr,
    double texScale = 0.65,
    double texOffsetX = 0.0,
    double texOffsetY = 0.0)
{
    targetW = std::max(1, targetW);
    targetH = std::max(1, targetH);

    QImage out(targetW, targetH, QImage::Format_RGBA8888_Premultiplied);
    if (bgTexture && !bgTexture->isNull()) {
        QPainter bgP(&out);
        fillRectTextured(bgP, QRectF(0, 0, targetW, targetH), *bgTexture, bgColor, texScale, texOffsetX, texOffsetY);
    } else {
        out.fill(bgColor);
    }

    if (!page.pyramid || !page.pageSize.isValid() || page.pageSize.isEmpty()) {
        return out;
    }

    const double scale = std::min(
        static_cast<double>(targetW) / static_cast<double>(page.pageSize.width()),
        static_cast<double>(targetH) / static_cast<double>(page.pageSize.height()));
    std::size_t mip = 0;
    if (scale < 1.0) {
        const std::size_t count = page.pyramid->levelCount();
        for (std::size_t lvl = 1; lvl < count; ++lvl) {
            const QSize lsz = page.pyramid->sizeAtLevel(lvl);
            if (lsz.width() >= targetW && lsz.height() >= targetH) {
                mip = lvl;
            } else {
                break;
            }
        }
    }

    QImage sampled;
    if (auto dev = page.pyramid->deviceAtLevel(mip)) {
        const QSize srcSz = page.pyramid->sizeAtLevel(mip);
        if (srcSz.isValid() && !srcSz.isEmpty()) {
            QImage levelImg(srcSz, QImage::Format_RGBA8888_Premultiplied);
            levelImg.fill(Qt::transparent);
            dev->readRect(QRect(QPoint(0, 0), srcSz), levelImg.bits(), static_cast<int>(levelImg.bytesPerLine()));
            sampled = (srcSz == QSize(targetW, targetH))
                ? std::move(levelImg)
                : levelImg.scaled(targetW, targetH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
    }

    if (!sampled.isNull()) {
        QPainter p(&out);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.drawImage(0, 0, sampled);
    }
    return out;
}

bool prepareUniformHeightLeaves(
    const std::vector<BookBindingPageInput>& pages,
    int maxTotalWidth,
    int minH,
    int maxH,
    const QColor& bgColor,
    const QImage* bgTexture,
    const BookBindingProgressFn& report,
    const std::atomic<bool>* cancelFlag,
    std::vector<PreparedLeaf>& outLeaves,
    int& outContentH)
{
    if (report) {
        report(QStringLiteral("正在读取书页尺寸..."), 0.08);
    }
    std::vector<int> heights;
    heights.reserve(pages.size());
    for (const auto& pg : pages) {
        heights.push_back(std::max(1, pg.pageSize.height()));
    }
    std::sort(heights.begin(), heights.end());
    const int medH = heights.empty() ? 1000 : heights[heights.size() / 2U];

    int contentH = std::clamp(medH, minH, maxH);
    std::int64_t estimatedW = 0;
    for (const auto& pg : pages) {
        const int w = std::max(1, pg.pageSize.width());
        const int h = std::max(1, pg.pageSize.height());
        estimatedW += std::max(120, roundInt((static_cast<double>(w) * contentH) / static_cast<double>(h)));
    }
    if (estimatedW > maxTotalWidth && estimatedW > 0) {
        contentH = std::max(
            320,
            static_cast<int>(std::floor((static_cast<double>(contentH) * maxTotalWidth) / static_cast<double>(estimatedW))));
    }

    outLeaves.clear();
    outLeaves.reserve(pages.size());
    for (std::size_t i = 0; i < pages.size(); ++i) {
        if (isCancelled(cancelFlag)) {
            return false;
        }
        if (report) {
            report(
                QStringLiteral("正在整理第 %1 / %2 页...").arg(i + 1).arg(pages.size()),
                0.12 + (0.48 * static_cast<double>(i)) / static_cast<double>(pages.size()));
        }
        const int srcW = std::max(1, pages[i].pageSize.width());
        const int srcH = std::max(1, pages[i].pageSize.height());
        const int dstW = std::max(1, roundInt((static_cast<double>(srcW) * contentH) / static_cast<double>(srcH)));
        QImage img = extractPageAtSize(
            pages[i],
            dstW,
            contentH,
            bgColor,
            bgTexture,
            0.65,
            static_cast<double>(i) * 97.0,
            static_cast<double>(i) * 53.0);
        outLeaves.push_back(PreparedLeaf{std::move(img), dstW, contentH});
    }
    outContentH = contentH;
    return true;
}

bool prepareUniformBoxLeaves(
    const std::vector<BookBindingPageInput>& pages,
    int targetW,
    int targetH,
    const QColor& bgColor,
    const QImage* bgTexture,
    double texScale,
    const BookBindingProgressFn& report,
    const std::atomic<bool>* cancelFlag,
    std::vector<PreparedLeaf>& outLeaves)
{
    outLeaves.clear();
    outLeaves.reserve(pages.size());
    for (std::size_t i = 0; i < pages.size(); ++i) {
        if (isCancelled(cancelFlag)) {
            return false;
        }
        if (report) {
            report(
                QStringLiteral("正在整理第 %1 / %2 页...").arg(i + 1).arg(pages.size()),
                0.10 + (0.50 * static_cast<double>(i)) / static_cast<double>(pages.size()));
        }
        const int srcW = std::max(1, pages[i].pageSize.width());
        const int srcH = std::max(1, pages[i].pageSize.height());
        const double scale = std::min(
            static_cast<double>(targetW) / static_cast<double>(srcW),
            static_cast<double>(targetH) / static_cast<double>(srcH));
        const int fitW = std::max(1, std::min(targetW, roundInt(static_cast<double>(srcW) * scale)));
        const int fitH = std::max(1, std::min(targetH, roundInt(static_cast<double>(srcH) * scale)));

        const double offX = static_cast<double>(i) * 113.0;
        const double offY = static_cast<double>(i) * 67.0;
        QImage fitted = extractPageAtSize(pages[i], fitW, fitH, bgColor, bgTexture, texScale, offX, offY);
        outLeaves.push_back(PreparedLeaf{std::move(fitted), fitW, fitH});
    }
    return true;
}

void medianDimensions(const std::vector<BookBindingPageInput>& pages, int& outMedW, int& outMedH)
{
    std::vector<int> ws;
    std::vector<int> hs;
    ws.reserve(pages.size());
    hs.reserve(pages.size());
    for (const auto& pg : pages) {
        ws.push_back(std::max(1, pg.pageSize.width()));
        hs.push_back(std::max(1, pg.pageSize.height()));
    }
    std::sort(ws.begin(), ws.end());
    std::sort(hs.begin(), hs.end());
    outMedW = ws.empty() ? 700 : ws[ws.size() / 2U];
    outMedH = hs.empty() ? 900 : hs[hs.size() / 2U];
}

// =========================================================================
// 一 · 卷轴装（Scroll）：紫檀木轴铜帽 + 织纹素绫装裱 + 宣纸托底 + 朱红印泥鉴藏印
// =========================================================================
BookBindingComposeResult composeScroll(
    const std::vector<BookBindingPageInput>& pages,
    const BookBindingProgressFn& report,
    const std::atomic<bool>* cancelFlag,
    const BindingGlyphStamps* stamps)
{
    BookBindingComposeResult res;
    res.style = BookBindingStyle::Scroll;
    res.pageCount = static_cast<int>(pages.size());

    const BindingMaterialLibrary& mats = materialLibrary();

    std::vector<PreparedLeaf> leaves;
    int contentH = 0;
    if (!prepareUniformHeightLeaves(
            pages, 12800, 720, 1200, hexColor("#eee6d2"), &mats.xuanPaper, report, cancelFlag, leaves, contentH)) {
        res.cancelled = isCancelled(cancelFlag);
        res.errorMessage = res.cancelled ? QStringLiteral("已取消装帧。") : QStringLiteral("书页整理失败。");
        return res;
    }

    const int outerPadY = roundInt(contentH * 0.068);
    const int silkMarginY = roundInt(contentH * 0.088);
    const int seamGap = std::max(2, roundInt(contentH * 0.003));
    const int rollerW = std::max(46, roundInt(contentH * 0.062));
    const int knobW = roundInt(rollerW * 0.62);
    const int knobH = std::max(16, roundInt(outerPadY * 0.70));
    const int leftPadX = roundInt(contentH * 0.045);
    const int tailSilkW = roundInt(contentH * 0.085);
    const int headSilkW = roundInt(contentH * 0.125);
    const int endRodW = std::max(13, roundInt(contentH * 0.017));
    const int rightPadX = roundInt(contentH * 0.045);

    int pagesTotalW = 0;
    for (const auto& leaf : leaves) {
        pagesTotalW += leaf.width;
    }
    if (leaves.size() > 1U) {
        pagesTotalW += static_cast<int>(leaves.size() - 1U) * seamGap;
    }
    const int scrollH = contentH + silkMarginY * 2;
    const int scrollY = outerPadY;
    const int canvasH = scrollH + outerPadY * 2;

    const int rollerX = leftPadX;
    const int scrollX = rollerX + rollerW;
    const int pagesStartX = scrollX + tailSilkW;
    const int endRodX = pagesStartX + pagesTotalW + headSilkW;
    const int canvasW = endRodX + endRodW + rightPadX;

    const int contentY = scrollY + silkMarginY;
    const int innerFramePad = std::max(6, roundInt(contentH * 0.009));

    if (report) {
        report(QStringLiteral("正在绘制紫檀木轴与素绫实景装裱..."), 0.68);
    }

    QImage canvas(canvasW, canvasH, QImage::Format_RGBA8888_Premultiplied);
    if (canvas.isNull()) {
        res.errorMessage = QStringLiteral("卷轴装画布内存不足（%1×%2）。").arg(canvasW).arg(canvasH);
        return res;
    }

    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing, true);

    // 1. 老胡桃木书案底景
    drawWalnutDeskBackdrop(p, canvasW, canvasH, mats);

    // 2. 卷身与木轴整体柔和写实双层棚拍阴影
    {
        QPainterPath wholeShadow;
        wholeShadow.addRoundedRect(QRectF(scrollX - 4, scrollY, endRodX - scrollX + endRodW + 4, scrollH), 3.0, 3.0);
        wholeShadow.addRoundedRect(QRectF(rollerX, scrollY - 4, rollerW, scrollH + 8), 5.0, 5.0);
        const int kx = rollerX + roundInt((rollerW - knobW) * 0.5);
        wholeShadow.addRoundedRect(QRectF(kx, scrollY - knobH, knobW, knobH + 6), 4.0, 4.0);
        wholeShadow.addRoundedRect(QRectF(kx, scrollY + scrollH - 6, knobW, knobH + 6), 4.0, 4.0);
        drawStudioShadow(p, wholeShadow, 1.15);
    }

    // 3. 素绫织物卷身（真实经纬绫纹 + 上下包边微阴影）
    const QRectF silkRect(scrollX, scrollY, endRodX - scrollX, scrollH);
    fillRectTextured(p, silkRect, mats.silkLing, hexColor("#e4d9be"), 0.56, 23.0, 11.0);
    {
        QLinearGradient silkV(0, scrollY, 0, scrollY + scrollH);
        silkV.setColorAt(0.00, QColor(92, 72, 44, 64));
        silkV.setColorAt(0.02, QColor(255, 250, 238, 38));
        silkV.setColorAt(0.09, QColor(0, 0, 0, 0));
        silkV.setColorAt(0.91, QColor(0, 0, 0, 0));
        silkV.setColorAt(0.98, QColor(68, 52, 30, 46));
        silkV.setColorAt(1.00, QColor(42, 30, 16, 108));
        p.fillRect(silkRect, silkV);

        // 上下传统包边绫条折缝（极细明暗压痕，拒绝生硬矢量线）
        const double trimOff = std::max(7.0, silkMarginY * 0.11);
        p.setPen(QPen(QColor(118, 96, 64, 96), 1.0));
        p.drawLine(QPointF(scrollX, scrollY + trimOff), QPointF(endRodX, scrollY + trimOff));
        p.drawLine(QPointF(scrollX, scrollY + scrollH - trimOff), QPointF(endRodX, scrollY + scrollH - trimOff));
        p.setPen(QPen(QColor(255, 249, 235, 95), 0.9));
        p.drawLine(QPointF(scrollX, scrollY + trimOff + 1.1), QPointF(endRodX, scrollY + trimOff + 1.1));
        p.drawLine(QPointF(scrollX, scrollY + scrollH - trimOff + 1.1), QPointF(endRodX, scrollY + scrollH - trimOff + 1.1));
    }

    // 4. 画心古宣纸托底与传统细锦牙镶边
    const QRectF outerMount(
        pagesStartX - innerFramePad - 4,
        contentY - innerFramePad - 4,
        pagesTotalW + (innerFramePad + 4) * 2,
        contentH + (innerFramePad + 4) * 2);
    const QRectF innerMount(
        pagesStartX - innerFramePad,
        contentY - innerFramePad,
        pagesTotalW + innerFramePad * 2,
        contentH + innerFramePad * 2);

    // 细锦牙阶梯微暗边（正片叠底透出绫纹）
    p.save();
    p.setCompositionMode(QPainter::CompositionMode_Multiply);
    p.fillRect(outerMount, QColor(228, 216, 192, 255));
    p.setPen(QPen(QColor(148, 128, 94, 155), 1.1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(outerMount.adjusted(0.5, 0.5, -0.5, -0.5));
    p.restore();

    fillRectTextured(p, innerMount, mats.xuanPaper, hexColor("#f2ebd9"), 0.62, 41.0, 19.0);
    p.save();
    p.setCompositionMode(QPainter::CompositionMode_Multiply);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(168, 148, 114, 130), 1.0));
    p.drawRect(innerMount.adjusted(0.5, 0.5, -0.5, -0.5));
    p.restore();

    // 5. 左侧紫檀木轴、车旋轴头与古黄铜轴帽/轴箍
    {
        const int kx = rollerX + roundInt((rollerW - knobW) * 0.5);
        const QRectF topKnob(kx, scrollY - knobH, knobW, knobH + 5);
        const QRectF botKnob(kx, scrollY + scrollH - 5, knobW, knobH + 5);
        drawRealisticWoodCylinder(p, topKnob, 3.5, mats, 71.0, 13.0, false);
        drawRealisticWoodCylinder(p, botKnob, 3.5, mats, 71.0, 211.0, false);

        // 轴头外端古黄铜轴帽
        const double capH = std::max(4.0, knobH * 0.28);
        drawAntiqueBrassCollar(p, QRectF(kx, scrollY - knobH, knobW, capH));
        drawAntiqueBrassCollar(p, QRectF(kx, scrollY + scrollH + knobH - capH, knobW, capH));

        // 轴身本体
        const QRectF rollerRect(rollerX, scrollY - 4, rollerW, scrollH + 8);
        drawRealisticWoodCylinder(p, rollerRect, 4.5, mats, 19.0, 47.0, true);

        // 上下古黄铜束带轴箍
        const double collarH = std::max(5.5, contentH * 0.0075);
        drawAntiqueBrassCollar(p, QRectF(rollerX + 0.5, scrollY + 7.0, rollerW - 1.0, collarH));
        drawAntiqueBrassCollar(p, QRectF(rollerX + 0.5, scrollY + scrollH - 7.0 - collarH, rollerW - 1.0, collarH));
    }

    // 6. 木轴与右侧天杆投射在素绫上的柔和弧面阴影
    {
        const int rShadowW = roundInt(tailSilkW * 0.78);
        QLinearGradient rs(scrollX, 0, scrollX + rShadowW, 0);
        rs.setColorAt(0.00, QColor(14, 9, 4, 148));
        rs.setColorAt(0.18, QColor(18, 12, 6, 86));
        rs.setColorAt(0.52, QColor(22, 15, 8, 28));
        rs.setColorAt(1.00, QColor(0, 0, 0, 0));
        p.fillRect(QRectF(scrollX, scrollY, rShadowW, scrollH), rs);

        const int rodShW = roundInt(headSilkW * 0.34);
        QLinearGradient rodSh(endRodX, 0, endRodX - rodShW, 0);
        rodSh.setColorAt(0.00, QColor(16, 10, 5, 98));
        rodSh.setColorAt(0.35, QColor(20, 14, 8, 34));
        rodSh.setColorAt(1.00, QColor(0, 0, 0, 0));
        p.fillRect(QRectF(endRodX - rodShW, scrollY, rodShW, scrollH), rodSh);
    }

    // 7. 右侧紫檀天杆
    drawRealisticWoodCylinder(
        p,
        QRectF(endRodX, scrollY - 2, endRodW, scrollH + 4),
        3.0,
        mats,
        157.0,
        29.0,
        false);

    if (report) {
        report(QStringLiteral("正在合成卷轴装成品图..."), 0.85);
    }

    // 8. 自右向左（N-1 在最左，0 在最右）平裱书叶与细腻宣纸接缝
    int cursorX = pagesStartX;
    for (int idx = static_cast<int>(leaves.size()) - 1; idx >= 0; --idx) {
        if (isCancelled(cancelFlag)) {
            res.cancelled = true;
            res.errorMessage = QStringLiteral("已取消装帧。");
            return res;
        }
        const auto& leaf = leaves[static_cast<std::size_t>(idx)];
        const int y = contentY + (contentH - leaf.height) / 2;
        p.drawImage(cursorX, y, leaf.image);
        drawMountedLeafEdge(p, QRectF(cursorX, y, leaf.width, leaf.height));

        if (idx > 0) {
            const double seamX = static_cast<double>(cursorX + leaf.width) + static_cast<double>(seamGap) * 0.5;
            p.setPen(QPen(QColor(130, 110, 82, 82), std::max(1.0, seamGap * 0.7)));
            p.drawLine(QPointF(seamX, contentY), QPointF(seamX, contentY + contentH));
            p.setPen(QPen(QColor(255, 250, 238, 70), 0.8));
            p.drawLine(QPointF(seamX + 1.0, contentY), QPointF(seamX + 1.0, contentY + contentH));
        }
        cursorX += leaf.width + seamGap;
    }

    // 9. 引首素绫上朱红石印鉴藏印「藏」
    {
        const int sealSize = std::max(26, roundInt(contentH * 0.036));
        const int sealX = endRodX - roundInt((headSilkW + sealSize) * 0.5);
        const int sealY = contentY + roundInt(contentH * 0.08);
        drawRealisticCinnabarSeal(p, stamps, QRectF(sealX, sealY, sealSize, sealSize));
    }

    p.end();
    if (report) {
        report(QStringLiteral("卷轴装生成完成"), 1.0);
    }
    res.ok = true;
    res.image = std::move(canvas);
    res.size = res.image.size();
    res.title = QStringLiteral("卷轴装（%1页）").arg(pages.size());
    return res;
}

// =========================================================================
// 二 · 旋风装 / 龙鳞装（Whirlwind）：素绫底卷 + 紫檀木轴 + 龙鳞层叠柔影宣纸书叶
// =========================================================================
BookBindingComposeResult composeWhirlwind(
    const std::vector<BookBindingPageInput>& pages,
    const BookBindingProgressFn& report,
    const std::atomic<bool>* cancelFlag)
{
    BookBindingComposeResult res;
    res.style = BookBindingStyle::Whirlwind;
    res.pageCount = static_cast<int>(pages.size());

    const BindingMaterialLibrary& mats = materialLibrary();

    std::vector<PreparedLeaf> leaves;
    int contentH = 0;
    if (!prepareUniformHeightLeaves(
            pages, 12800, 680, 1080, hexColor("#efe7d2"), &mats.xuanPaper, report, cancelFlag, leaves, contentH)) {
        res.cancelled = isCancelled(cancelFlag);
        res.errorMessage = res.cancelled ? QStringLiteral("已取消装帧。") : QStringLiteral("书页整理失败。");
        return res;
    }

    const int outerPadY = roundInt(contentH * 0.072);
    const int baseSilkTop = roundInt(contentH * 0.092);
    const int baseSilkBot = roundInt(contentH * 0.112);
    const int rollerW = std::max(44, roundInt(contentH * 0.06));
    const int knobW = roundInt(rollerW * 0.62);
    const int knobH = std::max(16, roundInt(outerPadY * 0.68));
    const int leftPadX = roundInt(contentH * 0.045);
    const int tailSilkW = roundInt(contentH * 0.085);
    const int headSilkW = roundInt(contentH * 0.115);
    const int endRodW = std::max(13, roundInt(contentH * 0.016));
    const int rightPadX = roundInt(contentH * 0.045);

    const int n = static_cast<int>(leaves.size());
    const int stepY = (n > 1) ? std::clamp(roundInt(18.0 / static_cast<double>(n)), 2, 6) : 0;
    const int maxStaggerY = stepY * std::max(0, n - 1);
    const int scrollH = contentH + baseSilkTop + baseSilkBot + maxStaggerY;
    const int scrollY = outerPadY;
    const int canvasH = scrollH + outerPadY * 2;

    const int rollerX = leftPadX;
    const int scrollX = rollerX + rollerW;
    int cursorX = scrollX + tailSilkW;

    struct LeafPos {
        int idx;
        int x;
        int y;
        int w;
        int h;
    };
    std::vector<LeafPos> positions;
    positions.reserve(leaves.size());
    for (int i = n - 1; i >= 0; --i) {
        const auto& leaf = leaves[static_cast<std::size_t>(i)];
        const int rankFromLeft = n - 1 - i;
        const int y = scrollY + baseSilkTop + (n - 1 - rankFromLeft) * stepY;
        positions.push_back(LeafPos{i, cursorX, y, leaf.width, leaf.height});
        if (i > 0) {
            const int overlap = roundInt(
                std::min(leaf.width, leaves[static_cast<std::size_t>(i - 1)].width) * 0.18);
            cursorX += std::max(60, leaf.width - overlap);
        }
    }

    const LeafPos& lastLeaf = positions.back();
    const int contentRight = lastLeaf.x + lastLeaf.w;
    const int endRodX = contentRight + headSilkW;
    const int canvasW = endRodX + endRodW + rightPadX;

    if (report) {
        report(QStringLiteral("正在绘制龙鳞素绫底卷与层叠实景光影..."), 0.68);
    }

    QImage canvas(canvasW, canvasH, QImage::Format_RGBA8888_Premultiplied);
    if (canvas.isNull()) {
        res.errorMessage = QStringLiteral("旋风装画布内存不足（%1×%2）。").arg(canvasW).arg(canvasH);
        return res;
    }

    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing, true);

    drawWalnutDeskBackdrop(p, canvasW, canvasH, mats);

    // 整体双层柔和投影
    {
        QPainterPath wholeShadow;
        wholeShadow.addRoundedRect(QRectF(scrollX - 4, scrollY, endRodX - scrollX + endRodW + 4, scrollH), 3.0, 3.0);
        wholeShadow.addRoundedRect(QRectF(rollerX, scrollY - 4, rollerW, scrollH + 8), 5.0, 5.0);
        const int kx = rollerX + roundInt((rollerW - knobW) * 0.5);
        wholeShadow.addRoundedRect(QRectF(kx, scrollY - knobH, knobW, knobH + 6), 4.0, 4.0);
        wholeShadow.addRoundedRect(QRectF(kx, scrollY + scrollH - 6, knobW, knobH + 6), 4.0, 4.0);
        drawStudioShadow(p, wholeShadow, 1.15);
    }

    // 素绫龙鳞底卷
    const QRectF silkRect(scrollX, scrollY, endRodX - scrollX, scrollH);
    fillRectTextured(p, silkRect, mats.silkLing, hexColor("#ddd0b0"), 0.58, 73.0, 31.0);
    {
        // 略微温润偏沉的古旧底卷色调（使上方亮色宣纸鳞叶自然跳出）
        p.fillRect(silkRect, QColor(96, 74, 42, 26));

        QLinearGradient silkV(0, scrollY, 0, scrollY + scrollH);
        silkV.setColorAt(0.00, QColor(78, 58, 34, 72));
        silkV.setColorAt(0.025, QColor(255, 248, 232, 30));
        silkV.setColorAt(0.10, QColor(0, 0, 0, 0));
        silkV.setColorAt(0.90, QColor(0, 0, 0, 0));
        silkV.setColorAt(1.00, QColor(42, 30, 16, 110));
        p.fillRect(silkRect, silkV);

        const double trimOff = std::max(8.0, baseSilkTop * 0.12);
        p.setPen(QPen(QColor(112, 90, 58, 92), 1.0));
        p.drawLine(QPointF(scrollX, scrollY + trimOff), QPointF(endRodX, scrollY + trimOff));
        p.drawLine(QPointF(scrollX, scrollY + scrollH - trimOff), QPointF(endRodX, scrollY + scrollH - trimOff));

        // 底部鳞叶定位隐线（极淡自然压痕）
        const double baseLineY = scrollY + scrollH - baseSilkBot * 0.45;
        p.setPen(QPen(QColor(110, 88, 56, 52), 1.0));
        p.drawLine(QPointF(scrollX + tailSilkW - 8, baseLineY), QPointF(contentRight + 8, baseLineY));
    }

    // 左侧紫檀木轴、车旋轴头与黄铜轴箍
    {
        const int kx = rollerX + roundInt((rollerW - knobW) * 0.5);
        drawRealisticWoodCylinder(p, QRectF(kx, scrollY - knobH, knobW, knobH + 5), 3.5, mats, 101.0, 17.0, false);
        drawRealisticWoodCylinder(p, QRectF(kx, scrollY + scrollH - 5, knobW, knobH + 5), 3.5, mats, 101.0, 223.0, false);
        const double capH = std::max(4.0, knobH * 0.28);
        drawAntiqueBrassCollar(p, QRectF(kx, scrollY - knobH, knobW, capH));
        drawAntiqueBrassCollar(p, QRectF(kx, scrollY + scrollH + knobH - capH, knobW, capH));

        drawRealisticWoodCylinder(p, QRectF(rollerX, scrollY - 4, rollerW, scrollH + 8), 4.5, mats, 31.0, 61.0, true);
        const double collarH = std::max(5.5, contentH * 0.0075);
        drawAntiqueBrassCollar(p, QRectF(rollerX + 0.5, scrollY + 7.0, rollerW - 1.0, collarH));
        drawAntiqueBrassCollar(p, QRectF(rollerX + 0.5, scrollY + scrollH - 7.0 - collarH, rollerW - 1.0, collarH));

        const int rsW = roundInt(tailSilkW * 0.78);
        QLinearGradient rs(scrollX, 0, scrollX + rsW, 0);
        rs.setColorAt(0.00, QColor(14, 9, 4, 148));
        rs.setColorAt(0.22, QColor(18, 12, 6, 72));
        rs.setColorAt(1.00, QColor(0, 0, 0, 0));
        p.fillRect(QRectF(scrollX, scrollY, rsW, scrollH), rs);
    }

    // 右侧天杆与微阴影
    {
        const int rodShW = roundInt(headSilkW * 0.32);
        QLinearGradient rodSh(endRodX, 0, endRodX - rodShW, 0);
        rodSh.setColorAt(0.0, QColor(16, 10, 5, 94));
        rodSh.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.fillRect(QRectF(endRodX - rodShW, scrollY, rodShW, scrollH), rodSh);

        drawRealisticWoodCylinder(
            p,
            QRectF(endRodX, scrollY - 2, endRodW, scrollH + 4),
            3.0,
            mats,
            191.0,
            43.0,
            false);
    }

    if (report) {
        report(QStringLiteral("正在合成旋风装（龙鳞装）成品图..."), 0.86);
    }

    const int padX = std::max(6, roundInt(contentH * 0.009));
    const int padY = std::max(6, roundInt(contentH * 0.009));

    // 逐叶由下至上鳞次叠压（每叶带真实高斯柔影 + 宣纸外缘 + 右侧粘口压痕）
    for (std::size_t orderIdx = 0; orderIdx < positions.size(); ++orderIdx) {
        if (isCancelled(cancelFlag)) {
            res.cancelled = true;
            res.errorMessage = QStringLiteral("已取消装帧。");
            return res;
        }
        const LeafPos& pos = positions[orderIdx];
        const QRectF leafCard(pos.x - padX, pos.y - padY, pos.w + padX * 2, pos.h + padY * 2);

        QPainterPath cardPath;
        cardPath.addRoundedRect(leafCard, 1.5, 1.5);
        // 鳞叶向左下方投射真实柔软层叠阴影
        drawSoftDropShadow(p, cardPath, -7.5, 6.0, 14.0, 0.46, QColor(18, 12, 6));
        drawSoftDropShadow(p, cardPath, -2.0, 2.0, 3.5, 0.42, QColor(14, 9, 4));

        // 宣纸书叶底纸（每页纹理偏移错开）
        fillRectTextured(
            p,
            leafCard,
            mats.xuanPaper,
            hexColor("#f3ecda"),
            0.62,
            static_cast<double>(orderIdx) * 131.0,
            static_cast<double>(orderIdx) * 79.0);

        // 书叶内容本体
        p.drawImage(pos.x, pos.y, leaves[static_cast<std::size_t>(pos.idx)].image);

        // 龙鳞叶翘起微光（左侧悬空页缘柔亮，右侧粘贴处轻微压入阴影）
        {
            QLinearGradient curl(leafCard.left(), 0, leafCard.right(), 0);
            curl.setColorAt(0.00, QColor(255, 252, 244, 34));
            curl.setColorAt(0.06, QColor(255, 252, 244, 14));
            curl.setColorAt(0.24, QColor(0, 0, 0, 0));
            curl.setColorAt(0.93, QColor(0, 0, 0, 0));
            curl.setColorAt(0.975, QColor(52, 38, 22, 42));
            curl.setColorAt(1.00, QColor(36, 26, 14, 72));
            p.fillRect(leafCard, curl);
        }

        // 右侧鳞口胶粘细压痕
        const double gx = static_cast<double>(pos.x + pos.w) - 5.0;
        p.setPen(QPen(QColor(112, 92, 62, 74), 0.9));
        p.drawLine(QPointF(gx, leafCard.top() + 2.0), QPointF(gx, leafCard.bottom() - 2.0));

        // 纸张自然边缘细边线
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(146, 128, 98, 115), 1.0));
        p.drawRect(leafCard.adjusted(0.5, 0.5, -0.5, -0.5));
    }

    p.end();
    if (report) {
        report(QStringLiteral("旋风装生成完成"), 1.0);
    }
    res.ok = true;
    res.image = std::move(canvas);
    res.size = res.image.size();
    res.title = QStringLiteral("旋风装（%1页）").arg(pages.size());
    return res;
}

// =========================================================================
// 三 · 经折装（Accordion）：宋锦硬书衣 + 题签 + 真实折面透视与山/谷折光影
// =========================================================================
BookBindingComposeResult composeAccordion(
    const std::vector<BookBindingPageInput>& pages,
    const BookBindingProgressFn& report,
    const std::atomic<bool>* cancelFlag,
    const BindingGlyphStamps* stamps)
{
    BookBindingComposeResult res;
    res.style = BookBindingStyle::Accordion;
    res.pageCount = static_cast<int>(pages.size());

    const BindingMaterialLibrary& mats = materialLibrary();

    std::vector<PreparedLeaf> leaves;
    int contentH = 0;
    if (!prepareUniformHeightLeaves(
            pages, 12600, 700, 1120, hexColor("#efe7d2"), &mats.xuanPaper, report, cancelFlag, leaves, contentH)) {
        res.cancelled = isCancelled(cancelFlag);
        res.errorMessage = res.cancelled ? QStringLiteral("已取消装帧。") : QStringLiteral("书页整理失败。");
        return res;
    }

    const int outerPad = roundInt(contentH * 0.068);
    const int leafPadY = roundInt(contentH * 0.055);
    const int leafPadX = roundInt(contentH * 0.024);
    const int zigOffset = std::max(10, roundInt(contentH * 0.017));
    const int coverW = std::max(104, roundInt(contentH * 0.165));
    const int pagePanelH = contentH + leafPadY * 2;
    const int coverH = pagePanelH + 12;

    struct Panel {
        std::size_t leafIdx;
        int panelW;
    };
    std::vector<Panel> panels;
    panels.reserve(leaves.size());
    int totalPagesW = 0;
    for (int i = static_cast<int>(leaves.size()) - 1; i >= 0; --i) {
        const int pw = leaves[static_cast<std::size_t>(i)].width + leafPadX * 2;
        panels.push_back(Panel{static_cast<std::size_t>(i), pw});
        totalPagesW += pw;
    }

    const int canvasW = outerPad * 2 + coverW * 2 + totalPagesW;
    const int canvasH = outerPad * 2 + coverH + zigOffset * 2;
    const int baseY = outerPad + zigOffset;

    const int leftCoverX = outerPad;
    const int pagesStartX = leftCoverX + coverW;
    const int rightCoverX = pagesStartX + totalPagesW;

    if (report) {
        report(QStringLiteral("正在绘制经折装宋锦书衣与山谷折面光影..."), 0.68);
    }

    QImage canvas(canvasW, canvasH, QImage::Format_RGBA8888_Premultiplied);
    if (canvas.isNull()) {
        res.errorMessage = QStringLiteral("经折装画布内存不足（%1×%2）。").arg(canvasW).arg(canvasH);
        return res;
    }

    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing, true);

    drawWalnutDeskBackdrop(p, canvasW, canvasH, mats);

    // 随真实折页起伏锯齿轮廓投射的双层柔和棚拍阴影
    {
        QPainterPath bookSilhouette;
        bookSilhouette.addRoundedRect(QRectF(leftCoverX, baseY - 5, coverW, coverH), 3.0, 3.0);
        int cxS = pagesStartX;
        for (std::size_t i = 0; i < panels.size(); ++i) {
            const Panel& pan = panels[i];
            const double yL = (i % 2U == 0U) ? static_cast<double>(baseY) : static_cast<double>(baseY + zigOffset);
            const double yR = (i % 2U == 0U) ? static_cast<double>(baseY + zigOffset) : static_cast<double>(baseY);
            QPolygonF poly;
            poly << QPointF(cxS, yL)
                 << QPointF(cxS + pan.panelW, yR)
                 << QPointF(cxS + pan.panelW, yR + pagePanelH)
                 << QPointF(cxS, yL + pagePanelH);
            bookSilhouette.addPolygon(poly);
            cxS += pan.panelW;
        }
        bookSilhouette.addRoundedRect(QRectF(rightCoverX, baseY - 5, coverW, coverH), 3.0, 3.0);
        drawStudioShadow(p, bookSilhouette, 1.25);
    }

    // 左侧后书衣（靛蓝宋锦）
    drawRealisticBrocadeCover(p, QRectF(leftCoverX, baseY - 5, coverW, coverH), mats, false, 11.0, 23.0);

    // 右侧前书衣（靛蓝宋锦）+ 宣纸竖排题签「经折装」
    {
        const QRectF rightCoverRect(rightCoverX, baseY - 5, coverW, coverH);
        drawRealisticBrocadeCover(p, rightCoverRect, mats, true, 163.0, 47.0);

        const int labelW = roundInt(coverW * 0.29);
        const int labelH = roundInt(coverH * 0.42);
        const int labelX = rightCoverX + roundInt(coverW * 0.54);
        const int labelY = baseY + roundInt(coverH * 0.10);
        const QRectF slipRect(labelX, labelY, labelW, labelH);

        drawRealisticTitleSlip(p, slipRect, mats, 59.0, [&](QPainter& sp) {
            const QString chars[3] = {QStringLiteral("经"), QStringLiteral("折"), QStringLiteral("装")};
            const double glyphBox = std::max(14.0, labelW * 0.72);
            const double centerYFrac[3] = {0.25, 0.50, 0.75};
            for (int k = 0; k < 3; ++k) {
                const double cy = labelY + labelH * centerYFrac[k];
                drawKaiGlyph(
                    sp,
                    stamps,
                    chars[k],
                    QRectF(labelX + (labelW - glyphBox) * 0.5, cy - glyphBox * 0.5, glyphBox, glyphBox),
                    hexColor("#241b13", 0.90),
                    true);
            }
        });
    }

    if (report) {
        report(QStringLiteral("正在合成经折装成品图..."), 0.86);
    }

    // 中间交替折叠宣纸面板（含真实纸面倾斜透视、斜面方向光、山折高光与谷折深影）
    int cx = pagesStartX;
    for (std::size_t i = 0; i < panels.size(); ++i) {
        if (isCancelled(cancelFlag)) {
            res.cancelled = true;
            res.errorMessage = QStringLiteral("已取消装帧。");
            return res;
        }
        const Panel& pan = panels[i];
        const double yL = (i % 2U == 0U) ? static_cast<double>(baseY) : static_cast<double>(baseY + zigOffset);
        const double yR = (i % 2U == 0U) ? static_cast<double>(baseY + zigOffset) : static_cast<double>(baseY);
        const double slope = (yR - yL) / std::max(1.0, static_cast<double>(pan.panelW));

        QPolygonF poly;
        poly << QPointF(cx, yL)
             << QPointF(cx + pan.panelW, yR)
             << QPointF(cx + pan.panelW, yR + pagePanelH)
             << QPointF(cx, yL + pagePanelH);
        QPainterPath panelPath;
        panelPath.addPolygon(poly);

        p.save();
        p.setClipPath(panelPath);

        // 1. 宣纸底纹
        fillRectTextured(
            p,
            QRectF(cx, baseY, pan.panelW, pagePanelH + zigOffset),
            mats.xuanPaper,
            hexColor("#f1e9d5"),
            0.62,
            static_cast<double>(i) * 149.0,
            static_cast<double>(i) * 83.0);

        // 2. 随折面微倾贴合书页（保持清晰无失真，同时与上下折缘严格平行）
        {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            QTransform shearTf;
            shearTf.translate(static_cast<double>(cx), yL);
            shearTf.shear(0.0, slope);
            p.setTransform(shearTf, true);
            p.drawImage(leafPadX, leafPadY, leaves[pan.leafIdx].image);
            drawMountedLeafEdge(
                p,
                QRectF(leafPadX, leafPadY, leaves[pan.leafIdx].width, leaves[pan.leafIdx].height));
            p.restore();
        }

        // 3. 山折/谷折方向斜射光与深谷遮蔽
        QLinearGradient fg(cx, 0, cx + pan.panelW, 0);
        if (i % 2U == 0U) {
            // 向右下方折入谷底：左侧受光，右侧折谷加深
            fg.setColorAt(0.00, QColor(255, 250, 238, 22));
            fg.setColorAt(0.42, QColor(255, 250, 238, 4));
            fg.setColorAt(0.84, QColor(32, 22, 12, 28));
            fg.setColorAt(0.95, QColor(24, 16, 8, 66));
            fg.setColorAt(1.00, QColor(16, 10, 4, 118));
        } else {
            // 从谷底向右上方折起成山脊：左侧深谷阴影，右侧迎光提亮
            fg.setColorAt(0.00, QColor(16, 10, 4, 122));
            fg.setColorAt(0.06, QColor(24, 16, 8, 68));
            fg.setColorAt(0.24, QColor(36, 26, 14, 24));
            fg.setColorAt(0.70, QColor(255, 250, 238, 6));
            fg.setColorAt(1.00, QColor(255, 252, 242, 34));
        }
        p.fillRect(QRectF(cx, baseY, pan.panelW, pagePanelH + zigOffset), fg);

        // 与左右书衣接合处的紧贴微投影
        if (i == 0U) {
            QLinearGradient lCovSh(cx, 0, cx + 18, 0);
            lCovSh.setColorAt(0.0, QColor(12, 14, 18, 92));
            lCovSh.setColorAt(1.0, QColor(0, 0, 0, 0));
            p.fillRect(QRectF(cx, baseY, 18, pagePanelH + zigOffset), lCovSh);
        }
        if (i + 1U == panels.size()) {
            QLinearGradient rCovSh(cx + pan.panelW, 0, cx + pan.panelW - 18, 0);
            rCovSh.setColorAt(0.0, QColor(12, 14, 18, 92));
            rCovSh.setColorAt(1.0, QColor(0, 0, 0, 0));
            p.fillRect(QRectF(cx + pan.panelW - 18, baseY, 18, pagePanelH + zigOffset), rCovSh);
        }
        p.restore();

        // 上下斜边真实纸缘细轮廓
        p.setPen(QPen(QColor(138, 120, 90, 118), 1.0));
        p.drawLine(QPointF(cx, yL), QPointF(cx + pan.panelW, yR));
        p.drawLine(QPointF(cx, yL + pagePanelH), QPointF(cx + pan.panelW, yR + pagePanelH));

        // 清晰自然的山脊/谷底折痕线
        if (i > 0U) {
            const bool isValley = (i % 2U == 1U);
            const double creaseY0 = isValley ? static_cast<double>(baseY + zigOffset) : static_cast<double>(baseY);
            const double creaseY1 = creaseY0 + pagePanelH;
            if (isValley) {
                p.setPen(QPen(QColor(34, 24, 14, 140), 1.6));
                p.drawLine(QPointF(cx, creaseY0), QPointF(cx, creaseY1));
            } else {
                p.setPen(QPen(QColor(255, 252, 242, 165), 1.4));
                p.drawLine(QPointF(cx, creaseY0), QPointF(cx, creaseY1));
                p.setPen(QPen(QColor(110, 92, 64, 58), 0.9));
                p.drawLine(QPointF(cx - 1.2, creaseY0), QPointF(cx - 1.2, creaseY1));
            }
        }
        cx += pan.panelW;
    }

    p.end();
    if (report) {
        report(QStringLiteral("经折装生成完成"), 1.0);
    }
    res.ok = true;
    res.image = std::move(canvas);
    res.size = res.image.size();
    res.title = QStringLiteral("经折装（%1页）").arg(pages.size());
    return res;
}

// =========================================================================
// 四 · 蝴蝶装（Butterfly）：厚叠书口 + 微弧拱起双翼宣纸 + 中缝深影粘脊
// =========================================================================
BookBindingComposeResult composeButterfly(
    const std::vector<BookBindingPageInput>& pages,
    const BookBindingProgressFn& report,
    const std::atomic<bool>* cancelFlag)
{
    BookBindingComposeResult res;
    res.style = BookBindingStyle::Butterfly;
    res.pageCount = static_cast<int>(pages.size());

    const BindingMaterialLibrary& mats = materialLibrary();

    if (report) {
        report(QStringLiteral("正在读取书页尺寸..."), 0.06);
    }
    int medW = 700;
    int medH = 900;
    medianDimensions(pages, medW, medH);

    int wingH = std::clamp(medH, 640, 920);
    int wingW = std::clamp(roundInt((static_cast<double>(medW) * wingH) / std::max(1, medH)), 420, 760);

    const std::size_t spreadCount = (pages.size() <= 1U) ? 1U : ((pages.size() + 1U) / 2U);
    const std::int64_t approxW = 160 + (pages.size() <= 1U ? wingW : wingW * 2) + roundInt(wingW * 0.22);
    const std::int64_t approxH = 104 + static_cast<std::int64_t>(spreadCount) * (roundInt(wingH * 1.16) + 48);
    if (approxW * approxH > kMaxBindingCanvasPixels) {
        const double shrink = std::sqrt(static_cast<double>(kMaxBindingCanvasPixels) / static_cast<double>(approxW * approxH));
        wingH = std::max(280, static_cast<int>(std::floor(wingH * shrink)));
        wingW = std::max(200, static_cast<int>(std::floor(wingW * shrink)));
    }

    std::vector<PreparedLeaf> leaves;
    if (!prepareUniformBoxLeaves(pages, wingW, wingH, hexColor("#f1ead8"), &mats.xuanPaper, 0.62, report, cancelFlag, leaves)) {
        res.cancelled = isCancelled(cancelFlag);
        res.errorMessage = res.cancelled ? QStringLiteral("已取消装帧。") : QStringLiteral("书页整理失败。");
        return res;
    }

    struct Spread {
        int leftIdx = -1;
        int rightIdx = -1;
        int singleIdx = -1;
    };
    std::vector<Spread> spreads;
    if (leaves.size() == 1U) {
        spreads.push_back(Spread{-1, -1, 0});
    } else {
        for (std::size_t i = 0; i < leaves.size(); i += 2U) {
            Spread sp;
            sp.rightIdx = static_cast<int>(i);
            if (i + 1U < leaves.size()) {
                sp.leftIdx = static_cast<int>(i + 1U);
            }
            spreads.push_back(sp);
        }
    }

    constexpr int kOuterPadX = 68;
    constexpr int kOuterPadY = 56;
    constexpr int kSpreadGapY = 54;
    const int wingMarginOuter = roundInt(wingW * 0.11);
    const int wingMarginTop = roundInt(wingH * 0.085);
    const int wingMarginBot = roundInt(wingH * 0.075);
    constexpr int kSpineGap = 10;
    constexpr int kStackEdge = 20;

    const bool singleSpread = (spreads.size() == 1U && spreads[0].singleIdx >= 0);
    const int spreadContentW = singleSpread ? wingW : (wingW * 2 + kSpineGap);
    const int spreadW = spreadContentW + wingMarginOuter * 2;
    const int spreadH = wingH + wingMarginTop + wingMarginBot;
    const int canvasW = kOuterPadX * 2 + spreadW + kStackEdge * 2;
    const int canvasH = kOuterPadY * 2
        + static_cast<int>(spreads.size()) * spreadH
        + std::max(0, static_cast<int>(spreads.size()) - 1) * kSpreadGapY;

    if (report) {
        report(QStringLiteral("正在绘制蝴蝶装双翼弧面与实景纸堆书口..."), 0.70);
    }

    QImage canvas(canvasW, canvasH, QImage::Format_RGBA8888_Premultiplied);
    if (canvas.isNull()) {
        res.errorMessage = QStringLiteral("蝴蝶装画布内存不足（%1×%2）。").arg(canvasW).arg(canvasH);
        return res;
    }

    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing, true);

    drawWalnutDeskBackdrop(p, canvasW, canvasH, mats);

    const int gutterW = std::max(64, roundInt(spreadW * 0.095));

    for (std::size_t s = 0; s < spreads.size(); ++s) {
        if (isCancelled(cancelFlag)) {
            res.cancelled = true;
            res.errorMessage = QStringLiteral("已取消装帧。");
            return res;
        }
        const Spread& sp = spreads[s];
        const int sy = kOuterPadY + static_cast<int>(s) * (spreadH + kSpreadGapY);
        const int sx = kOuterPadX + kStackEdge;
        const int midX = sx + roundInt(spreadW * 0.5);

        // 底层极薄护封衬板微露边 + 柔和棚拍投影
        const QRectF baseCoverRect(sx - kStackEdge - 4, sy + 2, spreadW + kStackEdge * 2 + 8, spreadH - 2);
        drawStudioShadowRect(p, baseCoverRect, 4.0, 1.3);

        // 护封底层微露靛蓝布边（如真实宋版蝴蝶装护封外延）
        drawRealisticBrocadeCover(p, baseCoverRect, mats, false, static_cast<double>(s) * 97.0, 41.0);

        // 左右厚实多层宣纸书叶堆叠边
        {
            const QRectF leftStackRect(sx - kStackEdge, sy + 6, kStackEdge + 6, spreadH - 12);
            QPainterPath leftStackPath;
            leftStackPath.addRoundedRect(leftStackRect, 2.0, 2.0);
            drawRealisticPaperStackEdge(p, leftStackPath, leftStackRect, mats, false, 9);

            const QRectF rightStackRect(sx + spreadW - 6, sy + 6, kStackEdge + 6, spreadH - 12);
            QPainterPath rightStackPath;
            rightStackPath.addRoundedRect(rightStackRect, 2.0, 2.0);
            drawRealisticPaperStackEdge(p, rightStackPath, rightStackRect, mats, true, 9);
        }

        // 蝶翼微弧宣纸主体
        QPainterPath wingPath;
        wingPath.moveTo(sx, sy + 7);
        wingPath.quadTo(sx + spreadW * 0.25, sy - 5, midX, sy + 10);
        wingPath.quadTo(sx + spreadW * 0.75, sy - 5, sx + spreadW, sy + 7);
        wingPath.lineTo(sx + spreadW, sy + spreadH - 7);
        wingPath.quadTo(sx + spreadW * 0.75, sy + spreadH + 5, midX, sy + spreadH - 10);
        wingPath.quadTo(sx + spreadW * 0.25, sy + spreadH + 5, sx, sy + spreadH - 7);
        wingPath.closeSubpath();

        // 蝶翼顶叶压在下方书堆上的极细投影
        drawSoftDropShadow(p, wingPath, 0.0, 3.0, 5.5, 0.38, QColor(24, 16, 8));

        p.save();
        p.setClipPath(wingPath);

        fillRectTextured(
            p,
            QRectF(sx, sy - 6, spreadW, spreadH + 12),
            mats.xuanPaper,
            hexColor("#f3ecda"),
            0.62,
            static_cast<double>(s) * 167.0,
            static_cast<double>(s) * 91.0);

        auto drawCenteredWingLeaf = [&](int boxX, int boxY, int leafIdx) {
            const auto& lf = leaves[static_cast<std::size_t>(leafIdx)];
            const int px = boxX + (wingW - lf.width) / 2;
            const int py = boxY + (wingH - lf.height) / 2;
            p.drawImage(px, py, lf.image);
            drawMountedLeafEdge(p, QRectF(px, py, lf.width, lf.height));
        };

        if (sp.singleIdx >= 0) {
            drawCenteredWingLeaf(sx + wingMarginOuter, sy + wingMarginTop, sp.singleIdx);
        } else {
            if (sp.leftIdx >= 0) {
                drawCenteredWingLeaf(sx + wingMarginOuter, sy + wingMarginTop, sp.leftIdx);
            }
            if (sp.rightIdx >= 0) {
                drawCenteredWingLeaf(sx + wingMarginOuter + wingW + kSpineGap, sy + wingMarginTop, sp.rightIdx);
            }
        }

        // 双翼微弧全局漫射立体光影（左右翼拱顶微亮，外缘微沉）
        {
            QLinearGradient archLight(sx, 0, sx + spreadW, 0);
            archLight.setColorAt(0.00, QColor(42, 30, 16, 56));
            archLight.setColorAt(0.05, QColor(42, 30, 16, 12));
            archLight.setColorAt(0.24, QColor(255, 252, 242, 26));
            archLight.setColorAt(0.45, QColor(0, 0, 0, 0));
            archLight.setColorAt(0.55, QColor(0, 0, 0, 0));
            archLight.setColorAt(0.76, QColor(255, 252, 242, 24));
            archLight.setColorAt(0.95, QColor(42, 30, 16, 12));
            archLight.setColorAt(1.00, QColor(42, 30, 16, 56));
            p.fillRect(QRectF(sx, sy - 6, spreadW, spreadH + 12), archLight);
        }

        // 中缝版心深度粘连立体沟槽阴影 + 真实折脊线
        {
            const int gx = midX - roundInt(gutterW * 0.5);
            QLinearGradient bgut(gx, 0, gx + gutterW, 0);
            bgut.setColorAt(0.00, QColor(0, 0, 0, 0));
            bgut.setColorAt(0.26, QColor(40, 28, 14, 22));
            bgut.setColorAt(0.42, QColor(30, 20, 10, 82));
            bgut.setColorAt(0.485, QColor(18, 11, 5, 148));
            bgut.setColorAt(0.50, QColor(12, 7, 3, 178));
            bgut.setColorAt(0.515, QColor(18, 11, 5, 144));
            bgut.setColorAt(0.58, QColor(30, 20, 10, 78));
            bgut.setColorAt(0.74, QColor(40, 28, 14, 20));
            bgut.setColorAt(1.00, QColor(0, 0, 0, 0));
            p.fillRect(QRectF(gx, sy - 4, gutterW, spreadH + 8), bgut);

            p.setPen(QPen(QColor(22, 14, 7, 170), 1.4));
            p.drawLine(QPointF(midX, sy + 9), QPointF(midX, sy + spreadH - 9));
        }

        p.restore();

        // 蝶翼纸缘自然细描边
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(156, 138, 108, 118), 1.1));
        p.drawPath(wingPath);
    }

    p.end();
    if (report) {
        report(QStringLiteral("蝴蝶装生成完成"), 1.0);
    }
    res.ok = true;
    res.image = std::move(canvas);
    res.size = res.image.size();
    res.title = QStringLiteral("蝴蝶装（%1页）").arg(pages.size());
    return res;
}

// =========================================================================
// 五 · 包背装（WrappedBack）：靛蓝宋锦全包书脊 + 3D 纸捻压痕 + 题签 + 正折厚书口
// =========================================================================
BookBindingComposeResult composeWrappedBack(
    const std::vector<BookBindingPageInput>& pages,
    const BookBindingProgressFn& report,
    const std::atomic<bool>* cancelFlag,
    const BindingGlyphStamps* stamps)
{
    BookBindingComposeResult res;
    res.style = BookBindingStyle::WrappedBack;
    res.pageCount = static_cast<int>(pages.size());

    const BindingMaterialLibrary& mats = materialLibrary();

    if (report) {
        report(QStringLiteral("正在读取书页尺寸..."), 0.06);
    }
    int medW = 700;
    int medH = 900;
    medianDimensions(pages, medW, medH);

    int pageH = std::clamp(medH, 640, 920);
    int pageW = std::clamp(roundInt((static_cast<double>(medW) * pageH) / std::max(1, medH)), 420, 820);

    const std::int64_t approxW = 128 + roundInt(pageW * 1.2) + 26;
    const std::int64_t approxH = 100 + static_cast<std::int64_t>(pages.size()) * (roundInt(pageH * 1.12) + 48);
    if (approxW * approxH > kMaxBindingCanvasPixels) {
        const double shrink = std::sqrt(static_cast<double>(kMaxBindingCanvasPixels) / static_cast<double>(approxW * approxH));
        pageH = std::max(280, static_cast<int>(std::floor(pageH * shrink)));
        pageW = std::max(200, static_cast<int>(std::floor(pageW * shrink)));
    }

    std::vector<PreparedLeaf> leaves;
    if (!prepareUniformBoxLeaves(pages, pageW, pageH, hexColor("#f1ead8"), &mats.xuanPaper, 0.62, report, cancelFlag, leaves)) {
        res.cancelled = isCancelled(cancelFlag);
        res.errorMessage = res.cancelled ? QStringLiteral("已取消装帧。") : QStringLiteral("书页整理失败。");
        return res;
    }

    constexpr int kOuterPadX = 68;
    constexpr int kOuterPadY = 54;
    constexpr int kGapY = 50;
    const int spineW = std::max(68, roundInt(pageW * 0.12));
    const int marginTop = roundInt(pageH * 0.06);
    const int marginBot = roundInt(pageH * 0.055);
    const int marginInner = roundInt(pageW * 0.042);
    const int marginFore = roundInt(pageW * 0.045);
    constexpr int kForeEdgeThickness = 26;

    const int bookH = pageH + marginTop + marginBot;
    const int paperW = pageW + marginInner + marginFore;
    const int totalBookW = spineW + paperW + kForeEdgeThickness;
    const int canvasW = kOuterPadX * 2 + totalBookW;
    const int canvasH = kOuterPadY * 2
        + static_cast<int>(leaves.size()) * bookH
        + std::max(0, static_cast<int>(leaves.size()) - 1) * kGapY;

    if (report) {
        report(QStringLiteral("正在绘制包背布面书脊、纸捻压眼与正折书口..."), 0.70);
    }

    QImage canvas(canvasW, canvasH, QImage::Format_RGBA8888_Premultiplied);
    if (canvas.isNull()) {
        res.errorMessage = QStringLiteral("包背装画布内存不足（%1×%2）。").arg(canvasW).arg(canvasH);
        return res;
    }

    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing, true);

    drawWalnutDeskBackdrop(p, canvasW, canvasH, mats);

    for (std::size_t i = 0; i < leaves.size(); ++i) {
        if (isCancelled(cancelFlag)) {
            res.cancelled = true;
            res.errorMessage = QStringLiteral("已取消装帧。");
            return res;
        }
        const int by = kOuterPadY + static_cast<int>(i) * (bookH + kGapY);
        const int bx = kOuterPadX;
        const int paperX = bx + spineW;
        const int foreX = paperX + paperW;

        const int pinY1 = by + roundInt(bookH * 0.27);
        const int pinY2 = by + roundInt(bookH * 0.73);
        const int labelW = std::max(22, roundInt(spineW * 0.40));
        const int labelH = roundInt(bookH * 0.24);
        const int labelX = bx + roundInt((spineW - labelW) * 0.46);
        const int labelY = by + roundInt(bookH * 0.38);

        // 1. 整册柔和双层棚拍投影
        drawStudioShadowRect(p, QRectF(bx, by - 4, totalBookW, bookH + 8), 4.0, 1.3);

        // 2. 底层外延宋锦硬封底
        drawRealisticBrocadeCover(
            p,
            QRectF(bx, by - 5, spineW + paperW + 8, bookH + 10),
            mats,
            false,
            static_cast<double>(i) * 107.0,
            static_cast<double>(i) * 59.0);

        // 3. 右侧弧形正折厚书口
        {
            QPainterPath forePath;
            forePath.moveTo(foreX - 2, by + 2);
            forePath.lineTo(foreX + kForeEdgeThickness - 4, by + 5);
            forePath.quadTo(
                foreX + kForeEdgeThickness + 3,
                by + bookH * 0.5,
                foreX + kForeEdgeThickness - 4,
                by + bookH - 5);
            forePath.lineTo(foreX - 2, by + bookH - 2);
            forePath.closeSubpath();
            drawRealisticPaperStackEdge(
                p,
                forePath,
                QRectF(foreX - 2, by + 2, kForeEdgeThickness + 6, bookH - 4),
                mats,
                true,
                11);
        }

        // 4. 宣纸书页底面 + 用户内容
        const QRectF paperRect(paperX, by, paperW, bookH);
        fillRectTextured(
            p,
            paperRect,
            mats.xuanPaper,
            hexColor("#f2ebd8"),
            0.62,
            static_cast<double>(i) * 139.0,
            static_cast<double>(i) * 73.0);

        const auto& lf = leaves[i];
        const int contentX = paperX + marginInner + (pageW - lf.width) / 2;
        const int contentY = by + marginTop + (pageH - lf.height) / 2;
        p.drawImage(contentX, contentY, lf.image);
        drawMountedLeafEdge(p, QRectF(contentX, contentY, lf.width, lf.height));

        // 左侧包背书脊卷压柔影 & 右侧折口轻微曲度明暗
        {
            QLinearGradient spSh(paperX, 0, paperX + 34, 0);
            spSh.setColorAt(0.00, QColor(14, 12, 10, 132));
            spSh.setColorAt(0.28, QColor(24, 18, 12, 54));
            spSh.setColorAt(0.68, QColor(32, 24, 14, 14));
            spSh.setColorAt(1.00, QColor(0, 0, 0, 0));
            p.fillRect(QRectF(paperX, by, 34, bookH), spSh);

            QLinearGradient foSh(paperX + paperW, 0, paperX + paperW - 22, 0);
            foSh.setColorAt(0.00, QColor(42, 30, 16, 62));
            foSh.setColorAt(0.45, QColor(48, 36, 20, 18));
            foSh.setColorAt(1.00, QColor(0, 0, 0, 0));
            p.fillRect(QRectF(paperX + paperW - 22, by, 22, bookH), foSh);

            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(156, 138, 108, 110), 1.0));
            p.drawRect(paperRect.adjusted(0.5, 0.5, -0.5, -0.5));
        }

        // 5. 左侧全包背靛蓝宋锦立体书脊（圆弧光影 + 书脊压槽 + 纸捻暗眼）
        const QRectF spineRect(bx, by - 5, spineW, bookH + 10);
        {
            QPainterPath spinePath;
            spinePath.addRoundedRect(spineRect, 4.0, 4.0);
            p.save();
            p.setClipPath(spinePath);
            fillRectTextured(
                p,
                spineRect,
                mats.brocadeIndigo,
                hexColor("#28374a"),
                0.48,
                static_cast<double>(i) * 89.0 + 31.0,
                static_cast<double>(i) * 53.0);

            // 书脊柱弧立体受光
            QLinearGradient wrapLight(bx, 0, bx + spineW, 0);
            wrapLight.setColorAt(0.00, QColor(6, 10, 14, 155));
            wrapLight.setColorAt(0.18, QColor(255, 248, 236, 36));
            wrapLight.setColorAt(0.42, QColor(255, 248, 236, 14));
            wrapLight.setColorAt(0.76, QColor(8, 12, 18, 48));
            wrapLight.setColorAt(0.86, QColor(6, 10, 16, 130)); // 压槽暗影
            wrapLight.setColorAt(0.91, QColor(255, 248, 236, 26)); // 压槽外沿回光
            wrapLight.setColorAt(1.00, QColor(6, 10, 14, 118));
            p.fillRect(spineRect, wrapLight);

            // 上下包边倒角光影
            QLinearGradient capV(0, spineRect.top(), 0, spineRect.bottom());
            capV.setColorAt(0.00, QColor(255, 246, 230, 48));
            capV.setColorAt(0.025, QColor(0, 0, 0, 0));
            capV.setColorAt(0.975, QColor(0, 0, 0, 0));
            capV.setColorAt(1.00, QColor(6, 8, 12, 132));
            p.fillRect(spineRect, capV);

            // 真实 3D 布面凹陷纸捻暗眼（内部纸捻顶起/压入布纹的柔和凹坑）
            const double pinX = bx + spineW * 0.72;
            for (int py : {pinY1, pinY2}) {
                QRadialGradient dimple(QPointF(pinX - 1.2, py - 1.2), 7.5);
                dimple.setColorAt(0.00, QColor(4, 7, 12, 175));
                dimple.setColorAt(0.50, QColor(8, 12, 18, 105));
                dimple.setColorAt(0.82, QColor(255, 246, 230, 38));
                dimple.setColorAt(1.00, QColor(0, 0, 0, 0));
                p.setPen(Qt::NoPen);
                p.setBrush(dimple);
                p.drawEllipse(QPointF(pinX, py), 7.2, 7.2);
            }
            p.restore();
        }

        // 6. 书脊古宣纸竖排页签「包 背 N」
        const QRectF slipRect(labelX, labelY, labelW, labelH);
        drawRealisticTitleSlip(p, slipRect, mats, static_cast<double>(i) * 71.0, [&](QPainter& sp) {
            const double gSize = std::max(14.0, labelW * 0.84);
            drawKaiGlyph(
                sp,
                stamps,
                QStringLiteral("包"),
                QRectF(labelX + (labelW - gSize) * 0.5, labelY + labelH * 0.25 - gSize * 0.5, gSize, gSize),
                hexColor("#241b13", 0.90),
                true);
            drawKaiGlyph(
                sp,
                stamps,
                QStringLiteral("背"),
                QRectF(labelX + (labelW - gSize) * 0.5, labelY + labelH * 0.52 - gSize * 0.5, gSize, gSize),
                hexColor("#241b13", 0.90),
                true);
            drawNumberLabel(
                sp,
                stamps,
                static_cast<int>(i + 1U),
                QRectF(labelX + 2, labelY + labelH * 0.72, labelW - 4, std::max(12.0, labelH * 0.22)),
                hexColor("#5a4428", 0.88),
                true);
        });
    }

    p.end();
    if (report) {
        report(QStringLiteral("包背装生成完成"), 1.0);
    }
    res.ok = true;
    res.image = std::move(canvas);
    res.size = res.image.size();
    res.title = QStringLiteral("包背装（%1页）").arg(pages.size());
    return res;
}

// =========================================================================
// 六 · 贝叶经 / 梵夹装（PalmLeaf）：紫檀阴刻护经木板 + 棕榈叶脉条叶 + 双孔朱红绞绳
// =========================================================================
BookBindingComposeResult composePalmLeaf(
    const std::vector<BookBindingPageInput>& pages,
    const BookBindingProgressFn& report,
    const std::atomic<bool>* cancelFlag)
{
    BookBindingComposeResult res;
    res.style = BookBindingStyle::PalmLeaf;
    res.pageCount = static_cast<int>(pages.size());

    const BindingMaterialLibrary& mats = materialLibrary();

    if (report) {
        report(QStringLiteral("正在读取书页尺寸..."), 0.06);
    }
    int medW = 800;
    int medH = 600;
    medianDimensions(pages, medW, medH);

    int leafContentH = std::clamp(medH, 380, 540);
    int leafContentW = std::clamp(
        roundInt((static_cast<double>(medW) * leafContentH) / std::max(1, medH)),
        460,
        1080);

    const std::int64_t approxW = 184 + roundInt(leafContentW * 1.28);
    const std::int64_t approxH = 274 + static_cast<std::int64_t>(pages.size()) * (leafContentH + 62);
    if (approxW * approxH > kMaxBindingCanvasPixels) {
        const double shrink = std::sqrt(static_cast<double>(kMaxBindingCanvasPixels) / static_cast<double>(approxW * approxH));
        leafContentH = std::max(220, static_cast<int>(std::floor(leafContentH * shrink)));
        leafContentW = std::max(280, static_cast<int>(std::floor(leafContentW * shrink)));
    }

    std::vector<PreparedLeaf> leaves;
    if (!prepareUniformBoxLeaves(pages, leafContentW, leafContentH, hexColor("#e4cfa0"), &mats.palmLeaf, 0.72, report, cancelFlag, leaves)) {
        res.cancelled = isCancelled(cancelFlag);
        res.errorMessage = res.cancelled ? QStringLiteral("已取消装帧。") : QStringLiteral("书页整理失败。");
        return res;
    }

    constexpr int kOuterPadX = 68;
    constexpr int kOuterPadY = 64;
    constexpr int kBoardH = 58;
    constexpr int kBoardOverhangX = 30;
    const int sideWingW = std::max(98, roundInt(leafContentW * 0.145));
    constexpr int kLeafPadY = 22;
    constexpr int kLeafGapY = 20;

    const int leafStripW = leafContentW + sideWingW * 2;
    const int leafStripH = leafContentH + kLeafPadY * 2;
    const int boardW = leafStripW + kBoardOverhangX * 2;
    const int canvasW = kOuterPadX * 2 + boardW;
    const int stackH = static_cast<int>(leaves.size()) * leafStripH
        + std::max(0, static_cast<int>(leaves.size()) - 1) * kLeafGapY;
    const int topBoardY = kOuterPadY;
    const int leavesStartY = topBoardY + kBoardH + 22;
    const int botBoardY = leavesStartY + stackH + 22;
    const int canvasH = botBoardY + kBoardH + kOuterPadY;

    const int boardX = kOuterPadX;
    const int leafX = kOuterPadX + kBoardOverhangX;
    const int holeLeftX = leafX + roundInt(sideWingW * 0.52);
    const int holeRightX = leafX + leafStripW - roundInt(sideWingW * 0.52);
    constexpr double kHoleR = 9.5;

    if (report) {
        report(QStringLiteral("正在绘制紫檀护经夹板、天然贝叶与朱红绞绳..."), 0.70);
    }

    QImage canvas(canvasW, canvasH, QImage::Format_RGBA8888_Premultiplied);
    if (canvas.isNull()) {
        res.errorMessage = QStringLiteral("贝叶经画布内存不足（%1×%2）。").arg(canvasW).arg(canvasH);
        return res;
    }

    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing, true);

    drawWalnutDeskBackdrop(p, canvasW, canvasH, mats);

    // 写实紫檀护经木夹板（水平木纹 + 3D 倒角厚木板光影 + 阴刻双线凹槽 + 穿绳圆孔）
    auto drawCarvedSutraBoard = [&](int y, double texOffset) {
        const QRectF bRect(boardX, y, boardW, kBoardH);
        QPainterPath bPath;
        bPath.addRoundedRect(bRect, 9.0, 9.0);
        drawStudioShadow(p, bPath, 1.25);

        p.save();
        p.setClipPath(bPath);
        fillRectTextured(p, bRect, mats.woodRosewoodHoriz, hexColor("#4a2917"), 0.58, texOffset, texOffset * 0.5);

        // 厚木板 3D 倒角与包浆温润顶光
        QLinearGradient bevelV(0, y, 0, y + kBoardH);
        bevelV.setColorAt(0.00, QColor(255, 232, 198, 72));
        bevelV.setColorAt(0.08, QColor(255, 224, 182, 22));
        bevelV.setColorAt(0.32, QColor(0, 0, 0, 0));
        bevelV.setColorAt(0.76, QColor(14, 6, 2, 74));
        bevelV.setColorAt(0.92, QColor(8, 3, 1, 145));
        bevelV.setColorAt(1.00, QColor(4, 2, 1, 195));
        p.fillRect(bRect, bevelV);

        QLinearGradient bevelH(boardX, 0, boardX + boardW, 0);
        bevelH.setColorAt(0.00, QColor(10, 4, 2, 118));
        bevelH.setColorAt(0.03, QColor(0, 0, 0, 0));
        bevelH.setColorAt(0.97, QColor(0, 0, 0, 0));
        bevelH.setColorAt(1.00, QColor(10, 4, 2, 128));
        p.fillRect(bRect, bevelH);

        // 阴刻双槽雕刻框（上/左暗影 + 下/右亮边 + 隐约做旧描金包浆）
        const QRectF grooveRect(boardX + 15.0, y + 11.0, boardW - 30.0, kBoardH - 22.0);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(14, 6, 2, 165), 2.0));
        p.drawRoundedRect(grooveRect, 4.5, 4.5);
        p.setPen(QPen(QColor(214, 174, 108, 86), 1.0));
        p.drawRoundedRect(grooveRect.translated(0.8, 0.9), 4.5, 4.5);

        // 护经板穿绳孔
        const double bcy = y + kBoardH * 0.5;
        for (int hx : {holeLeftX, holeRightX}) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(12, 6, 3, 210));
            p.drawEllipse(QPointF(hx, bcy), kHoleR * 0.88, kHoleR * 0.88);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(212, 176, 128, 72), 1.0));
            p.drawArc(QRectF(hx - kHoleR * 0.88, bcy - kHoleR * 0.88, kHoleR * 1.76, kHoleR * 1.76), 210 * 16, 130 * 16);
        }
        p.restore();
    };

    // 1. 上护经木夹板
    drawCarvedSutraBoard(topBoardY, 19.0);

    // 2. 天然棕榈贝叶条叶叠放
    for (std::size_t i = 0; i < leaves.size(); ++i) {
        if (isCancelled(cancelFlag)) {
            res.cancelled = true;
            res.errorMessage = QStringLiteral("已取消装帧。");
            return res;
        }
        const int ly = leavesStartY + static_cast<int>(i) * (leafStripH + kLeafGapY);
        const double cy = static_cast<double>(ly) + static_cast<double>(leafStripH) * 0.5;
        const QRectF stripRect(leafX, ly, leafStripW, leafStripH);

        QPainterPath stripPath;
        stripPath.addRoundedRect(stripRect, 18.0, 18.0);
        drawStudioShadow(p, stripPath, 1.05);

        p.save();
        p.setClipPath(stripPath);

        // 天然棕榈叶横脉肌理
        fillRectTextured(
            p,
            stripRect,
            mats.palmLeaf,
            hexColor("#dfcb9a"),
            0.76,
            static_cast<double>(i) * 143.0,
            static_cast<double>(i) * 89.0);

        // 古贝叶边缘自然氧化褐化包浆（边缘略深、中段温润）
        QLinearGradient edgePatinaV(0, ly, 0, ly + leafStripH);
        edgePatinaV.setColorAt(0.00, QColor(98, 66, 28, 92));
        edgePatinaV.setColorAt(0.07, QColor(118, 86, 42, 22));
        edgePatinaV.setColorAt(0.50, QColor(255, 248, 224, 16));
        edgePatinaV.setColorAt(0.93, QColor(102, 70, 30, 26));
        edgePatinaV.setColorAt(1.00, QColor(74, 48, 18, 112));
        p.fillRect(stripRect, edgePatinaV);

        QLinearGradient edgePatinaH(leafX, 0, leafX + leafStripW, 0);
        edgePatinaH.setColorAt(0.00, QColor(88, 58, 24, 96));
        edgePatinaH.setColorAt(0.04, QColor(0, 0, 0, 0));
        edgePatinaH.setColorAt(0.96, QColor(0, 0, 0, 0));
        edgePatinaH.setColorAt(1.00, QColor(88, 58, 24, 96));
        p.fillRect(stripRect, edgePatinaH);

        // 传统褐色漆墨细栏框（正片叠底透出叶脉）
        p.save();
        p.setCompositionMode(QPainter::CompositionMode_Multiply);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(116, 86, 46, 138), 1.1));
        p.drawRoundedRect(stripRect.adjusted(12.0, 10.0, -12.0, -10.0), 10.0, 10.0);
        p.restore();

        // 左右对称 3D 穿绳孔（磨润护圈 + 深暗透底孔洞 + 孔壁纤维斜切反光）
        for (int hx : {holeLeftX, holeRightX}) {
            // 穿孔周边长期摩挲包浆晕环
            QRadialGradient wear(QPointF(hx, cy), kHoleR + 10.0);
            wear.setColorAt(0.45, QColor(82, 54, 24, 95));
            wear.setColorAt(0.75, QColor(108, 76, 38, 42));
            wear.setColorAt(1.00, QColor(0, 0, 0, 0));
            p.setPen(Qt::NoPen);
            p.setBrush(wear);
            p.drawEllipse(QPointF(hx, cy), kHoleR + 10.0, kHoleR + 10.0);

            // 细墨描孔环
            p.save();
            p.setCompositionMode(QPainter::CompositionMode_Multiply);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(110, 78, 38, 132), 1.1));
            p.drawEllipse(QPointF(hx, cy), kHoleR + 6.5, kHoleR + 6.5);
            p.restore();

            // 孔洞透出底部深案面 + 3D 孔壁内阴影
            QRadialGradient holeInterior(QPointF(hx + 1.5, cy + 1.5), kHoleR);
            holeInterior.setColorAt(0.00, QColor(32, 24, 18, 255));
            holeInterior.setColorAt(0.72, QColor(18, 12, 8, 255));
            holeInterior.setColorAt(1.00, QColor(8, 5, 3, 255));
            p.setPen(Qt::NoPen);
            p.setBrush(holeInterior);
            p.drawEllipse(QPointF(hx, cy), kHoleR, kHoleR);

            // 孔洞右下方纤维切面微亮边
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(246, 224, 178, 130), 1.1));
            p.drawArc(QRectF(hx - kHoleR, cy - kHoleR, kHoleR * 2.0, kHoleR * 2.0), 215 * 16, 120 * 16);
        }

        // 书页内容嵌入居中（无缝平铺于连续棕榈叶脉之上，无多余矩形接缝）
        const auto& lf = leaves[i];
        const int cxLeaf = leafX + sideWingW + (leafContentW - lf.width) / 2;
        const int cyLeaf = ly + kLeafPadY + (leafContentH - lf.height) / 2;
        p.drawImage(cxLeaf, cyLeaf, lf.image);
        drawMountedLeafEdge(p, QRectF(cxLeaf, cyLeaf, lf.width, lf.height));

        p.restore();

        // 贝叶外沿自然氧化细边
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(118, 88, 46, 138), 1.2));
        p.drawPath(stripPath);
    }

    // 3. 下护经木夹板
    drawCarvedSutraBoard(botBoardY, 227.0);

    // 4. 贯穿上下夹板与双孔的写实朱红双股绞丝系绳 + 穿孔压暗节点 + 盘结与散穗
    for (int hx : {holeLeftX, holeRightX}) {
        const double cordYTop = static_cast<double>(topBoardY) - 10.0;
        const double cordYBot = static_cast<double>(botBoardY + kBoardH) + 10.0;
        drawTwistedCrimsonCord(p, static_cast<double>(hx), cordYTop, cordYBot, 3.6);

        // 在每处穿孔口压出细微入孔遮挡暗影，增强丝绳“穿过孔洞”的真实立体咬合感
        auto drawHolePinch = [&](double hy) {
            QRadialGradient pinch(QPointF(hx, hy), 6.2);
            pinch.setColorAt(0.0, QColor(12, 4, 3, 145));
            pinch.setColorAt(0.6, QColor(18, 6, 4, 64));
            pinch.setColorAt(1.0, QColor(0, 0, 0, 0));
            p.setPen(Qt::NoPen);
            p.setBrush(pinch);
            p.drawEllipse(QPointF(hx, hy), 6.2, 5.2);
        };
        drawHolePinch(static_cast<double>(topBoardY) + static_cast<double>(kBoardH) * 0.5);
        drawHolePinch(static_cast<double>(botBoardY) + static_cast<double>(kBoardH) * 0.5);
        for (std::size_t i = 0; i < leaves.size(); ++i) {
            const double cy = static_cast<double>(leavesStartY + static_cast<int>(i) * (leafStripH + kLeafGapY))
                + static_cast<double>(leafStripH) * 0.5;
            drawHolePinch(cy);
        }

        drawRealisticSilkKnot(p, static_cast<double>(hx), static_cast<double>(topBoardY) - 6.0, true);
        drawRealisticSilkKnot(p, static_cast<double>(hx), static_cast<double>(botBoardY + kBoardH) + 6.0, false);
    }

    p.end();
    if (report) {
        report(QStringLiteral("贝叶经装帧生成完成"), 1.0);
    }
    res.ok = true;
    res.image = std::move(canvas);
    res.size = res.image.size();
    res.title = QStringLiteral("贝叶经（%1页）").arg(pages.size());
    return res;
}

} // namespace

std::shared_ptr<const BindingGlyphStamps> BookBindingComposer::prepareGlyphStamps()
{
    auto stamps = std::make_shared<BindingGlyphStamps>();

    const QString kaiFamily = resolveFontFamily(
        {QStringLiteral("KaiTi"), QStringLiteral("STKaiti"), QStringLiteral("SimSun"), QStringLiteral("Microsoft YaHei UI")},
        {QStringLiteral("C:/Windows/Fonts/simkai.ttf"),
         QStringLiteral("C:/Windows/Fonts/simfang.ttf"),
         QStringLiteral("C:/Windows/Fonts/simsun.ttc"),
         QStringLiteral("C:/Windows/Fonts/msyh.ttc")},
        QStringLiteral("SimSun"));
    const QString sansFamily = resolveFontFamily(
        {QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Segoe UI"), QStringLiteral("Arial")},
        {QStringLiteral("C:/Windows/Fonts/msyh.ttc"),
         QStringLiteral("C:/Windows/Fonts/arial.ttf"),
         QStringLiteral("C:/Windows/Fonts/simkai.ttf")},
        kaiFamily);

    QFont kaiFont(kaiFamily);
    kaiFont.setPixelSize(96);
    for (const QString& ch : {
             QStringLiteral("藏"),
             QStringLiteral("经"),
             QStringLiteral("折"),
             QStringLiteral("装"),
             QStringLiteral("包"),
             QStringLiteral("背")}) {
        stamps->kaiAlphaMasks.emplace(ch, renderSingleGlyphMask(ch, kaiFont));
    }

    QFont sansFont(sansFamily);
    sansFont.setPixelSize(92);
    for (int d = 0; d <= 9; ++d) {
        const QString s = QString::number(d);
        stamps->sansAlphaMasks.emplace(s, renderSingleGlyphMask(s, sansFont));
    }
    return stamps;
}

BookBindingComposeResult BookBindingComposer::compose(
    BookBindingStyle style,
    const std::vector<BookBindingPageInput>& pages,
    const BookBindingProgressFn& progressFn,
    const std::atomic<bool>* cancelFlag,
    const std::shared_ptr<const BindingGlyphStamps>& stamps,
    const BookBindingComposeOptions& options)
{
    BookBindingComposeResult res;
    res.style = style;
    if (pages.empty()) {
        res.errorMessage = QStringLiteral("至少需要一页书页才能进行装帧。");
        return res;
    }

    std::shared_ptr<const BindingGlyphStamps> activeStamps = stamps;
    if (!activeStamps && QCoreApplication::instance()
        && QThread::currentThread() == QCoreApplication::instance()->thread()) {
        activeStamps = prepareGlyphStamps();
    }

    // 仅调整参与装帧的书页图片顺序；装帧形制本身的书衣、题签、包背页号等视觉元素顺序保持不变
    const bool reversePages = bookBindingStyleIsHorizontal(style)
        ? !options.rightToLeft
        : !options.topToBottom;
    std::vector<BookBindingPageInput> reversedPages;
    const std::vector<BookBindingPageInput>& orderedPages = [&]() -> const std::vector<BookBindingPageInput>& {
        if (!reversePages || pages.size() <= 1U) {
            return pages;
        }
        reversedPages.assign(pages.rbegin(), pages.rend());
        return reversedPages;
    }();

    switch (style) {
    case BookBindingStyle::Scroll:
        return composeScroll(orderedPages, progressFn, cancelFlag, activeStamps.get());
    case BookBindingStyle::Whirlwind:
        return composeWhirlwind(orderedPages, progressFn, cancelFlag);
    case BookBindingStyle::Accordion:
        return composeAccordion(orderedPages, progressFn, cancelFlag, activeStamps.get());
    case BookBindingStyle::Butterfly:
        return composeButterfly(orderedPages, progressFn, cancelFlag);
    case BookBindingStyle::WrappedBack:
        return composeWrappedBack(orderedPages, progressFn, cancelFlag, activeStamps.get());
    case BookBindingStyle::PalmLeaf:
        return composePalmLeaf(orderedPages, progressFn, cancelFlag);
    }
    res.errorMessage = QStringLiteral("不支持的装帧形制。");
    return res;
}

} // namespace yh::book
