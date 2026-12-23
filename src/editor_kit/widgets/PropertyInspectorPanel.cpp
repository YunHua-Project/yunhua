#include "editor_kit/widgets/PropertyInspectorPanel.h"

#include "algo/BlendMode.h"
#include "document/Document.h"
#include "editor_kit/tools/AiMattingTool.h"
#include "editor_kit/tools/AiRestoreTool.h"
#include "editor_kit/tools/AutoColorTool.h"
#include "editor_kit/tools/CloneStampTool.h"
#include "editor_kit/tools/CropTool.h"
#include "editor_kit/tools/HdRestoreTool.h"
#include "editor_kit/tools/LassoTool.h"
#include "editor_kit/tools/MoveTool.h"
#include "editor_kit/tools/SpotHealingTool.h"
#include "editor_kit/widgets/ColorCardSwatchGridWidget.h"
#include "editor_kit/widgets/CurveEditorWidget.h"
#include "editor_kit/widgets/HueRangeSliderWidget.h"

#include <QAbstractSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace yh::editor {

namespace {

QWidget* createSliderRow(const QString& labelText, int minVal, int maxVal, int initVal, const QString& suffix, QWidget* parent)
{
    auto* container = new QWidget(parent);
    auto* vLayout = new QVBoxLayout(container);
    vLayout->setContentsMargins(0, 0, 0, 0);
    vLayout->setSpacing(4);

    auto* topRow = new QHBoxLayout();
    topRow->setContentsMargins(0, 0, 0, 0);
    auto* title = new QLabel(labelText, container);
    title->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    auto* valueLabel = new QLabel(QStringLiteral("%1%2").arg(initVal).arg(suffix), container);
    valueLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
    topRow->addWidget(title);
    topRow->addStretch(1);
    topRow->addWidget(valueLabel);

    auto* slider = new QSlider(Qt::Horizontal, container);
    slider->setRange(minVal, maxVal);
    slider->setValue(initVal);

    QObject::connect(slider, &QSlider::valueChanged, valueLabel, [valueLabel, suffix](int val) {
        valueLabel->setText(QStringLiteral("%1%2").arg(val).arg(suffix));
    });

    vLayout->addLayout(topRow);
    vLayout->addWidget(slider);
    return container;
}

QLabel* createSectionTitle(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setStyleSheet(QStringLiteral(
        "color: #E2E2E2; font-size: 13px; font-weight: 600; padding-bottom: 4px; border-bottom: 1px solid #3D3D3D; background: transparent;"));
    return label;
}

struct BlendModeEntry {
    const char* label;
    algo::BlendMode mode;
    bool isPassThrough;
};

const BlendModeEntry kLayerBlendEntries[] = {
    {"正常 (Normal)", algo::BlendMode::Normal, false},
    {"正片叠底 (Multiply)", algo::BlendMode::Multiply, false},
    {"滤色 (Screen)", algo::BlendMode::Screen, false},
    {"叠加 (Overlay)", algo::BlendMode::Overlay, false},
    {"变暗 (Darken)", algo::BlendMode::Darken, false},
    {"变亮 (Lighten)", algo::BlendMode::Lighten, false},
};

const BlendModeEntry kGroupBlendEntries[] = {
    {"穿透 (Pass Through)", algo::BlendMode::Normal, true},
    {"正常 (Normal)", algo::BlendMode::Normal, false},
    {"正片叠底 (Multiply)", algo::BlendMode::Multiply, false},
    {"滤色 (Screen)", algo::BlendMode::Screen, false},
    {"叠加 (Overlay)", algo::BlendMode::Overlay, false},
    {"变暗 (Darken)", algo::BlendMode::Darken, false},
    {"变亮 (Lighten)", algo::BlendMode::Lighten, false},
};

} // namespace

PropertyInspectorPanel::PropertyInspectorPanel(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("propertyInspectorPanel"));
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumWidth(200);
    setMaximumWidth(320);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto* headerBar = new QWidget(this);
    headerBar->setObjectName(QStringLiteral("inspectorHeader"));
    headerBar->setFixedHeight(34);
    auto* headerLayout = new QHBoxLayout(headerBar);
    headerLayout->setContentsMargins(12, 0, 12, 0);

    m_headerLabel = new QLabel(QStringLiteral("属性"), headerBar);
    m_headerLabel->setObjectName(QStringLiteral("inspectorHeaderLabel"));
    headerLayout->addWidget(m_headerLabel);
    headerLayout->addStretch(1);

    rootLayout->addWidget(headerBar);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("inspectorScrollArea"));
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_pages = new QStackedWidget(m_scrollArea);
    m_pages->setObjectName(QStringLiteral("inspectorPages"));
    m_pages->setMinimumWidth(0);
    m_scrollArea->setWidget(m_pages);

    rootLayout->addWidget(m_scrollArea, 1);

    m_layerSection = createLayerPropertiesSection();
    rootLayout->addWidget(m_layerSection);

    auto registerPage = [this](ToolId id, QWidget* page) {
        page->setMinimumWidth(0);
        for (QComboBox* combo : page->findChildren<QComboBox*>()) {
            combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            combo->setMinimumContentsLength(4);
            combo->setMinimumWidth(0);
        }
        for (QPushButton* btn : page->findChildren<QPushButton*>()) {
            btn->setMinimumWidth(0);
            btn->setSizePolicy(QSizePolicy::Ignored, btn->sizePolicy().verticalPolicy());
        }
        for (QLineEdit* edit : page->findChildren<QLineEdit*>()) {
            edit->setMinimumWidth(0);
            edit->setSizePolicy(QSizePolicy::Ignored, edit->sizePolicy().verticalPolicy());
        }
        for (QCheckBox* chk : page->findChildren<QCheckBox*>()) {
            chk->setMinimumWidth(0);
            chk->setSizePolicy(QSizePolicy::Ignored, chk->sizePolicy().verticalPolicy());
        }
        for (QRadioButton* rb : page->findChildren<QRadioButton*>()) {
            rb->setMinimumWidth(0);
            rb->setSizePolicy(QSizePolicy::Ignored, rb->sizePolicy().verticalPolicy());
        }
        for (QListWidget* lv : page->findChildren<QListWidget*>()) {
            lv->setMinimumWidth(0);
            lv->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        }
        for (QLabel* lbl : page->findChildren<QLabel*>()) {
            if (lbl->wordWrap()) {
                lbl->setMinimumWidth(0);
                lbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            }
        }
        const int idx = m_pages->addWidget(page);
        m_pageIndexByTool[id] = idx;
    };

    registerPage(ToolId::None, createEmptyPage());
    registerPage(ToolId::Move, createMovePage());
    registerPage(ToolId::Lasso, createLassoPage());
    registerPage(ToolId::Crop, createCropPage());
    registerPage(ToolId::CloneStamp, createCloneStampPage());
    registerPage(ToolId::SpotHealing, createSpotHealingPage());
    registerPage(ToolId::AiAutoRestore, createAiRestorePage());
    registerPage(ToolId::AiMatting, createAiMattingPage());
    registerPage(ToolId::HdRestore, createHdRestorePage());
    registerPage(ToolId::LayerExtract, createLayerExtractPage());
    registerPage(ToolId::AutoColor, createAutoColorPage());
    registerPage(ToolId::ManualColor, createManualColorPage());
    registerPage(ToolId::Eyedropper, createEyedropperPage());

    setStyleSheet(QStringLiteral(R"(
        QWidget#propertyInspectorPanel {
            background-color: #303030;
            border: 1px solid #414141;
        }
        QWidget#inspectorHeader {
            background-color: #2B2B2B;
            border-bottom: 1px solid #3A3A3A;
        }
        QLabel#inspectorHeaderLabel {
            color: #DCDCDC;
            font-size: 13px;
            font-weight: 500;
            background: transparent;
        }
        QScrollArea, QWidget#inspectorPages {
            background-color: #303030;
        }
        QScrollArea#inspectorScrollArea QScrollBar:vertical {
            background: #282828;
            width: 6px;
        }
        QScrollArea#inspectorScrollArea QScrollBar::handle:vertical {
            background: #4C4C4C;
            border-radius: 3px;
            min-height: 24px;
        }
        QScrollArea#inspectorScrollArea QScrollBar::add-line:vertical,
        QScrollArea#inspectorScrollArea QScrollBar::sub-line:vertical {
            height: 0px;
        }
        QScrollArea#inspectorScrollArea QScrollBar::add-page:vertical,
        QScrollArea#inspectorScrollArea QScrollBar::sub-page:vertical {
            background: none;
        }
        QWidget#layerPropertiesSection {
            background-color: #2B2B2B;
            border-top: 1px solid #414141;
        }
        QCheckBox, QRadioButton {
            color: #CCCCCC;
            font-size: 12px;
            spacing: 6px;
            background: transparent;
        }
        QComboBox, QLineEdit, QSpinBox {
            background-color: #242424;
            color: #DCDCDC;
            border: 1px solid #4C4C4C;
            border-radius: 4px;
            padding: 3px 6px;
            font-size: 12px;
        }
        QListWidget#colorGradingLayerList {
            background-color: #222222;
            color: #DCDCDC;
            border: 1px solid #444444;
            border-radius: 4px;
            font-size: 12px;
            outline: none;
        }
        QListWidget#colorGradingLayerList::item {
            padding: 4px 5px;
            border-bottom: 1px solid #2D2D2D;
        }
        QListWidget#colorGradingLayerList::item:selected {
            background-color: #344B63;
            color: #FFFFFF;
        }
        QWidget#colorGradingEditorBox {
            background-color: #252525;
            border: 1px solid #414141;
            border-radius: 4px;
        }
        QPushButton[role="inspectorAction"] {
            background-color: #3E5A78;
            color: #EFEFEF;
            border: 1px solid #527CA8;
            border-radius: 4px;
            padding: 5px 8px;
            font-size: 12px;
        }
        QPushButton[role="inspectorAction"]:hover {
            background-color: #496B8F;
        }
        QPushButton[role="inspectorAction"]:disabled {
            background-color: #323942;
            color: #777F88;
            border-color: #3F4750;
        }
        QPushButton[role="inspectorSecondary"] {
            background-color: #3A3A3A;
            color: #DCDCDC;
            border: 1px solid #525252;
            border-radius: 4px;
            padding: 4px 6px;
            font-size: 11px;
        }
        QPushButton[role="inspectorSecondary"]:hover {
            background-color: #484848;
        }
        QPushButton[role="inspectorSecondary"]:checked {
            background-color: #344B63;
            color: #FFFFFF;
            border: 1px solid #5294E2;
        }
        QPushButton[role="inspectorSecondary"]:disabled {
            background-color: #2D2D2D;
            color: #6B6B6B;
            border-color: #3D3D3D;
        }
        QWidget#lassoTransformBar {
            background-color: #26313D;
            border: 1px solid #4A78A8;
            border-radius: 4px;
        }
        QWidget#autoColorPatchDetailBox {
            background-color: #252525;
            border: 1px solid #414141;
            border-radius: 4px;
        }
        QLabel#autoColorStatusLabel {
            background-color: #242424;
            border: 1px solid #3D3D3D;
            border-radius: 4px;
            padding: 5px 7px;
            color: #B8B8B8;
            font-size: 11px;
        }
        QSlider::groove:horizontal {
            height: 4px;
            background: #202020;
            border-radius: 2px;
        }
        QSlider::sub-page:horizontal {
            background: #4A90D9;
            border-radius: 2px;
        }
        QSlider::handle:horizontal {
            background: #D8D8D8;
            border: 1px solid #555555;
            width: 12px;
            height: 12px;
            margin: -4px 0;
            border-radius: 6px;
        }
    )"));

    setActiveTool(ToolId::None);
}

void PropertyInspectorPanel::setDocument(doc::Document* document)
{
    if (m_document == document) {
        return;
    }
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
    }
    m_document = document;
    if (m_document) {
        connect(m_document, &doc::Document::structureChanged, this, [this]() {
            syncLayerPropertiesFromDocument();
            syncSelectionActionStates();
            syncMoveFieldsFromToolAndDoc();
            syncAutoColorButtons();
        });
        connect(m_document, &doc::Document::activeSelectionChanged, this, [this](const QUuid&, const QUuid&) {
            syncLayerPropertiesFromDocument();
            syncSelectionActionStates();
            syncMoveFieldsFromToolAndDoc();
            syncAutoColorButtons();
        });
        connect(m_document, &doc::Document::nodePropertyChanged, this, [this](const QUuid&) {
            syncLayerPropertiesFromDocument();
            syncSelectionActionStates();
            syncMoveFieldsFromToolAndDoc();
            syncAutoColorButtons();
        });
        connect(m_document, &doc::Document::selectionChanged, this, &PropertyInspectorPanel::syncSelectionActionStates);
    }
    syncLayerPropertiesFromDocument();
    syncSelectionActionStates();
    syncMoveFieldsFromToolAndDoc();
    syncAutoColorButtons();
}

void PropertyInspectorPanel::setMoveTool(MoveTool* moveTool)
{
    if (m_moveTool == moveTool) {
        return;
    }
    m_moveTool = moveTool;
    syncMoveFieldsFromToolAndDoc();
}

void PropertyInspectorPanel::setCropTool(CropTool* cropTool)
{
    if (m_cropTool == cropTool) {
        return;
    }
    if (m_cropTool) {
        disconnect(m_cropTool, nullptr, this, nullptr);
    }
    m_cropTool = cropTool;
    if (m_cropTool) {
        connect(m_cropTool, &CropTool::cropRectChanged, this, [this](const QRect&) {
            syncCropFieldsFromTool();
        });
    }
    syncCropFieldsFromTool();
}

void PropertyInspectorPanel::setLassoTool(LassoTool* lassoTool)
{
    if (m_lassoTool == lassoTool) {
        return;
    }
    if (m_lassoTool) {
        disconnect(m_lassoTool, nullptr, this, nullptr);
    }
    m_lassoTool = lassoTool;
    if (m_lassoTool) {
        connect(m_lassoTool, &LassoTool::transformModeChanged, this, [this](LassoTransformMode) {
            syncSelectionActionStates();
        });
    }
    syncLassoFieldsFromTool();
    syncSelectionActionStates();
}

void PropertyInspectorPanel::setCloneStampTool(CloneStampTool* cloneTool)
{
    if (m_cloneStampTool == cloneTool) {
        return;
    }
    if (m_cloneStampTool) {
        disconnect(m_cloneStampTool, nullptr, this, nullptr);
    }
    m_cloneStampTool = cloneTool;
    if (m_cloneStampTool) {
        connect(m_cloneStampTool, &CloneStampTool::parametersChanged,
                this, &PropertyInspectorPanel::syncCloneStampFieldsFromTool);
    }
    syncCloneStampFieldsFromTool();
}

void PropertyInspectorPanel::setSpotHealingTool(SpotHealingTool* healingTool)
{
    if (m_spotHealingTool == healingTool) {
        return;
    }
    if (m_spotHealingTool) {
        disconnect(m_spotHealingTool, nullptr, this, nullptr);
    }
    m_spotHealingTool = healingTool;
    if (m_spotHealingTool) {
        connect(m_spotHealingTool, &SpotHealingTool::parametersChanged,
                this, &PropertyInspectorPanel::syncSpotHealingFieldsFromTool);
    }
    syncSpotHealingFieldsFromTool();
}

void PropertyInspectorPanel::setAiRestoreTool(AiRestoreTool* aiTool)
{
    if (m_aiRestoreTool == aiTool) {
        return;
    }
    if (m_aiRestoreTool) {
        disconnect(m_aiRestoreTool, nullptr, this, nullptr);
    }
    m_aiRestoreTool = aiTool;
    if (m_aiRestoreTool) {
        connect(m_aiRestoreTool, &AiRestoreTool::parametersChanged,
                this, &PropertyInspectorPanel::syncAiRestoreFieldsFromTool);
        connect(m_aiRestoreTool, &AiRestoreTool::maskChanged,
                this, &PropertyInspectorPanel::syncAiRestoreFieldsFromTool);
    }
    syncAiRestoreFieldsFromTool();
}

void PropertyInspectorPanel::setAiConfigSummary(
    const QString& promptModelName,
    const QString& restoreModelName,
    bool hasApiKey)
{
    if (!m_aiModelStatusLabel) {
        return;
    }
    const QString shownPromptModel = promptModelName.trimmed().isEmpty()
        ? QStringLiteral("doubao-seed-2-1-pro-260915")
        : promptModelName.trimmed();
    const QString shownRestoreModel = restoreModelName.trimmed().isEmpty()
        ? QStringLiteral("doubao-seedream-5-5-261028")
        : restoreModelName.trimmed();
    const QString keyBadge = hasApiKey
        ? QStringLiteral("<span style='color:#8FD694;'>已配置</span>")
        : QStringLiteral("<span style='color:#E8A860;'>未配置</span>");
    const QString summaryHtml = QStringLiteral("提示词 VL：%1<br/>修复模型：%2<br/>API Key：%3")
                                    .arg(shownPromptModel.toHtmlEscaped(), shownRestoreModel.toHtmlEscaped(), keyBadge);
    m_aiModelStatusLabel->setText(summaryHtml);
    if (m_hdModelStatusLabel) {
        m_hdModelStatusLabel->setText(summaryHtml);
    }
}

void PropertyInspectorPanel::setAiBusyState(bool busy, int progressPercent, const QString& statusText)
{
    m_aiBusy = busy;
    if (m_aiRunBtn) {
        m_aiRunBtn->setEnabled(!busy);
        m_aiRunBtn->setText(busy ? QStringLiteral("AI 修复中...") : QStringLiteral("执行 AI 修复 (Enter)"));
    }
    if (m_aiCancelBtn) {
        m_aiCancelBtn->setVisible(busy);
    }
    if (m_aiProgressBar) {
        m_aiProgressBar->setVisible(busy);
        m_aiProgressBar->setValue(std::clamp(progressPercent, 0, 100));
    }
    if (m_aiClearMaskBtn) {
        m_aiClearMaskBtn->setEnabled(!busy && m_aiRestoreTool && m_aiRestoreTool->hasMask());
    }
    if (m_aiRestoreLastBtn) {
        m_aiRestoreLastBtn->setEnabled(!busy && m_aiRestoreTool && m_aiRestoreTool->hasLastMask());
    }
    if (m_aiLoadSelBtn) {
        m_aiLoadSelBtn->setEnabled(!busy && m_document && !m_document->selection()->isEmpty());
    }
    if (m_aiAnalyzePromptBtn) {
        m_aiAnalyzePromptBtn->setEnabled(!busy && m_aiRestoreTool && m_aiRestoreTool->hasMask());
    }
    const bool hasResultLayer = !busy && m_aiRestoreTool && m_aiRestoreTool->hasResultLayer();
    if (m_aiCompareBtn) {
        m_aiCompareBtn->setEnabled(hasResultLayer);
    }
    if (m_aiEraseResultBtn) {
        m_aiEraseResultBtn->setEnabled(hasResultLayer);
    }
    if (m_aiStatusLabel && !statusText.isEmpty()) {
        m_aiStatusLabel->setStyleSheet(QStringLiteral("color: #9BD0FF; font-size: 11px; background: transparent;"));
        m_aiStatusLabel->setText(statusText);
        m_aiStatusLabel->setVisible(true);
    }
}

void PropertyInspectorPanel::setAiStatusMessage(const QString& message, bool isError)
{
    if (!m_aiStatusLabel) {
        return;
    }
    if (message.isEmpty()) {
        m_aiStatusLabel->setVisible(false);
        return;
    }
    m_aiStatusLabel->setStyleSheet(isError
        ? QStringLiteral("color: #F2A679; font-size: 11px; background: transparent;")
        : QStringLiteral("color: #8FD694; font-size: 11px; background: transparent;"));
    m_aiStatusLabel->setText(message);
    m_aiStatusLabel->setVisible(true);
}

void PropertyInspectorPanel::setAiMattingTool(AiMattingTool* mattingTool)
{
    if (m_aiMattingTool == mattingTool) {
        return;
    }
    if (m_aiMattingTool) {
        disconnect(m_aiMattingTool, nullptr, this, nullptr);
    }
    m_aiMattingTool = mattingTool;
    if (m_aiMattingTool) {
        connect(m_aiMattingTool, &AiMattingTool::parametersChanged,
                this, &PropertyInspectorPanel::syncAiMattingFieldsFromTool);
        connect(m_aiMattingTool, &AiMattingTool::promptsChanged,
                this, &PropertyInspectorPanel::syncAiMattingFieldsFromTool);
    }
    syncAiMattingFieldsFromTool();
}

void PropertyInspectorPanel::setAiMattingModelStatus(bool ready, const QString& detailText)
{
    if (!m_mattingModelStatusLabel) {
        return;
    }
    if (ready) {
        const QString desc = detailText.isEmpty()
            ? QStringLiteral("EdgeSAM 3x 离线模型已就绪")
            : detailText;
        m_mattingModelStatusLabel->setText(
            QStringLiteral("抠图引擎：<span style='color:#8FD694;'>%1</span>").arg(desc.toHtmlEscaped()));
    } else {
        const QString desc = detailText.isEmpty()
            ? QStringLiteral("未检测到离线模型 (models/matting)")
            : detailText;
        m_mattingModelStatusLabel->setText(
            QStringLiteral("抠图引擎：<span style='color:#E8A860;'>%1</span>").arg(desc.toHtmlEscaped()));
    }
}

void PropertyInspectorPanel::setAiMattingBusyState(bool busy, int progressPercent, const QString& statusText)
{
    m_mattingBusy = busy;
    const bool hasMatte = m_aiMattingTool && m_aiMattingTool->hasPreviewMatte();
    const bool hasPrompts = m_aiMattingTool && m_aiMattingTool->hasPrompts();
    if (m_mattingApplyBtn) {
        m_mattingApplyBtn->setEnabled(!busy && hasMatte);
        m_mattingApplyBtn->setText(busy ? QStringLiteral("AI 抠图计算中...") : QStringLiteral("应用抠图结果 (Enter)"));
    }
    if (m_mattingCancelBtn) {
        m_mattingCancelBtn->setVisible(busy);
    }
    if (m_mattingProgressBar) {
        m_mattingProgressBar->setVisible(busy);
        m_mattingProgressBar->setValue(std::clamp(progressPercent, 0, 100));
    }
    if (m_mattingUndoPromptBtn) {
        m_mattingUndoPromptBtn->setEnabled(!busy && hasPrompts);
    }
    if (m_mattingResetBtn) {
        m_mattingResetBtn->setEnabled(!busy && (hasPrompts || hasMatte));
    }
    if (m_mattingCompareBtn) {
        m_mattingCompareBtn->setEnabled(!busy && hasMatte);
    }
    if (m_mattingKeepBrushBtn) {
        m_mattingKeepBrushBtn->setEnabled(!busy && hasMatte);
    }
    if (m_mattingEraseBrushBtn) {
        m_mattingEraseBrushBtn->setEnabled(!busy && hasMatte);
    }
    if (m_mattingStatusLabel && !statusText.isEmpty()) {
        m_mattingStatusLabel->setStyleSheet(QStringLiteral("color: #9BD0FF; font-size: 11px; background: transparent;"));
        m_mattingStatusLabel->setText(statusText);
        m_mattingStatusLabel->setVisible(true);
    }
}

void PropertyInspectorPanel::setAiMattingStatusMessage(const QString& message, bool isError)
{
    if (!m_mattingStatusLabel) {
        return;
    }
    if (message.isEmpty()) {
        m_mattingStatusLabel->setVisible(false);
        return;
    }
    m_mattingStatusLabel->setStyleSheet(isError
        ? QStringLiteral("color: #F2A679; font-size: 11px; background: transparent;")
        : QStringLiteral("color: #8FD694; font-size: 11px; background: transparent;"));
    m_mattingStatusLabel->setText(message);
    m_mattingStatusLabel->setVisible(true);
}

void PropertyInspectorPanel::setHdRestoreTool(HdRestoreTool* hdTool)
{
    if (m_hdRestoreTool == hdTool) {
        return;
    }
    if (m_hdRestoreTool) {
        disconnect(m_hdRestoreTool, nullptr, this, nullptr);
    }
    m_hdRestoreTool = hdTool;
    if (m_hdRestoreTool) {
        connect(m_hdRestoreTool, &HdRestoreTool::parametersChanged,
                this, &PropertyInspectorPanel::syncHdRestoreFieldsFromTool);
    }
    syncHdRestoreFieldsFromTool();
}

void PropertyInspectorPanel::setHdBusyState(bool busy, int progressPercent, const QString& statusText)
{
    m_hdBusy = busy;
    if (m_hdRunBtn) {
        m_hdRunBtn->setEnabled(!busy);
        m_hdRunBtn->setText(busy ? QStringLiteral("高清修复中...") : QStringLiteral("执行高清修复 (Enter)"));
    }
    if (m_hdCancelBtn) {
        m_hdCancelBtn->setVisible(busy);
    }
    if (m_hdProgressBar) {
        m_hdProgressBar->setVisible(busy);
        m_hdProgressBar->setValue(std::clamp(progressPercent, 0, 100));
    }
    if (m_hdAnalyzePromptBtn) {
        m_hdAnalyzePromptBtn->setEnabled(!busy);
    }
    const bool hasResult = !busy && m_hdRestoreTool && m_hdRestoreTool->hasResultLayer();
    if (m_hdCurtainBtn) {
        m_hdCurtainBtn->setEnabled(hasResult);
    }
    if (m_hdCompareBtn) {
        m_hdCompareBtn->setEnabled(hasResult);
    }
    if (m_hdEraseResultBtn) {
        m_hdEraseResultBtn->setEnabled(hasResult);
    }
    if (m_hdStatusLabel && !statusText.isEmpty()) {
        m_hdStatusLabel->setStyleSheet(QStringLiteral("color: #9BD0FF; font-size: 11px; background: transparent;"));
        m_hdStatusLabel->setText(statusText);
        m_hdStatusLabel->setVisible(true);
    }
}

void PropertyInspectorPanel::setHdStatusMessage(const QString& message, bool isError)
{
    if (!m_hdStatusLabel) {
        return;
    }
    if (message.isEmpty()) {
        m_hdStatusLabel->setVisible(false);
        return;
    }
    m_hdStatusLabel->setStyleSheet(isError
        ? QStringLiteral("color: #F2A679; font-size: 11px; background: transparent;")
        : QStringLiteral("color: #8FD694; font-size: 11px; background: transparent;"));
    m_hdStatusLabel->setText(message);
    m_hdStatusLabel->setVisible(true);
}

void PropertyInspectorPanel::setAutoColorTool(AutoColorTool* autoColorTool)
{
    if (m_autoColorTool == autoColorTool) {
        return;
    }
    m_autoColorTool = autoColorTool;
}

void PropertyInspectorPanel::setAutoColorOptions(const algo::AutoColorCalibrationOptions& options)
{
    m_autoOptions = options;
    m_syncingAutoColor = true;
    if (m_autoStandardCombo) {
        m_autoStandardCombo->setCurrentIndex(static_cast<int>(options.standard));
    }
    if (m_autoSwatchGrid) {
        m_autoSwatchGrid->setStandard(options.standard);
    }
    m_syncingAutoColor = false;
    refreshAutoColorPatchEditor();
}

void PropertyInspectorPanel::setAutoColorHasImage(bool hasImage)
{
    m_autoHasImage = hasImage;
    syncAutoColorButtons();
}

void PropertyInspectorPanel::setAutoColorPreviewEnabled(bool enabled)
{
    m_syncingAutoColor = true;
    if (m_autoPreviewCheck) {
        m_autoPreviewCheck->setChecked(enabled);
    }
    m_syncingAutoColor = false;
}

void PropertyInspectorPanel::setAutoColorStrength(int percent)
{
    const int clamped = std::clamp(percent, 0, 100);
    m_syncingAutoColor = true;
    if (m_autoStrengthSlider) {
        m_autoStrengthSlider->setValue(clamped);
    }
    if (m_autoStrengthValueLabel) {
        m_autoStrengthValueLabel->setText(QStringLiteral("%1%").arg(clamped));
    }
    m_syncingAutoColor = false;
}

void PropertyInspectorPanel::setAutoColorHasActiveLut(bool hasLut)
{
    m_autoHasLut = hasLut;
    syncAutoColorButtons();
}

void PropertyInspectorPanel::setAutoColorResult(const std::optional<algo::AutoColorCalibrationResult>& result)
{
    m_autoResult = result;
    if (m_autoSwatchGrid) {
        m_autoSwatchGrid->setResult(result);
    }
    if (!result.has_value()) {
        m_autoSelectedPatch = -1;
        if (m_autoSwatchGrid) {
            m_autoSwatchGrid->setSelectedPatch(-1);
        }
        refreshAutoColorPatchEditor();
        syncAutoColorButtons();
        return;
    }

    if (!result->success) {
        setAutoColorStatus(
            result->errorMessage.isEmpty() ? QStringLiteral("未检测到 24 色卡。") : result->errorMessage,
            true);
        m_autoSelectedPatch = -1;
        if (m_autoSwatchGrid) {
            m_autoSwatchGrid->setSelectedPatch(-1);
        }
        refreshAutoColorPatchEditor();
        syncAutoColorButtons();
        return;
    }

    QString summary = QStringLiteral("ΔE2000 均值：%1 → %2（最大 %3）\n灰阶误差：%4 → %5")
                          .arg(result->meanDeltaEBefore, 0, 'f', 2)
                          .arg(result->meanDeltaEAfter, 0, 'f', 2)
                          .arg(result->maxDeltaEAfter, 0, 'f', 2)
                          .arg(result->grayBalanceErrorBefore, 0, 'f', 2)
                          .arg(result->grayBalanceErrorAfter, 0, 'f', 2);
    if (!result->warningMessage.isEmpty()) {
        summary += QStringLiteral("\n") + result->warningMessage;
    }
    setAutoColorStatus(summary, false);
    refreshAutoColorPatchEditor();
    syncAutoColorButtons();
}

void PropertyInspectorPanel::setAutoColorStatus(const QString& text, bool isError)
{
    if (!m_autoStatusLabel) {
        return;
    }
    const QString shown = text.isEmpty()
        ? QStringLiteral("点击「从参考色卡图校色…」选择同光源色卡参考图，在弹窗中定位色卡并执行自动校色。")
        : text;
    m_autoStatusLabel->setText(shown);
    m_autoStatusLabel->setStyleSheet(isError
        ? QStringLiteral("background-color: #2B2220; border: 1px solid #6E433A; border-radius: 4px; padding: 5px 7px; color: #F2A679; font-size: 11px;")
        : (text.isEmpty()
            ? QStringLiteral("background-color: #242424; border: 1px solid #3D3D3D; border-radius: 4px; padding: 5px 7px; color: #A6A6A6; font-size: 11px;")
            : QStringLiteral("background-color: #212A24; border: 1px solid #3C5E48; border-radius: 4px; padding: 5px 7px; color: #9ED9A8; font-size: 11px;")));
}

void PropertyInspectorPanel::selectAutoColorPatch(int patchIndex)
{
    const int next = (m_autoResult.has_value() && m_autoResult->success && patchIndex >= 0 && patchIndex < 24)
        ? patchIndex
        : -1;
    m_autoSelectedPatch = next;
    if (m_autoSwatchGrid) {
        m_autoSwatchGrid->setSelectedPatch(next);
    }
    refreshAutoColorPatchEditor();
}

void PropertyInspectorPanel::setActiveTool(ToolId id)
{
    m_activeTool = id;
    const auto it = m_pageIndexByTool.find(id);
    if (it != m_pageIndexByTool.end()) {
        for (int i = 0; i < m_pages->count(); ++i) {
            QWidget* w = m_pages->widget(i);
            if (!w) {
                continue;
            }
            if (i == it->second) {
                w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
            } else {
                w->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
            }
        }
        m_pages->setCurrentIndex(it->second);
        m_pages->updateGeometry();
    }
    if (id == ToolId::Move) {
        syncMoveFieldsFromToolAndDoc();
    } else if (id == ToolId::Crop) {
        syncCropFieldsFromTool();
    } else if (id == ToolId::Lasso) {
        syncLassoFieldsFromTool();
        syncSelectionActionStates();
    } else if (id == ToolId::CloneStamp) {
        syncCloneStampFieldsFromTool();
    } else if (id == ToolId::SpotHealing) {
        syncSpotHealingFieldsFromTool();
    } else if (id == ToolId::AiAutoRestore) {
        syncAiRestoreFieldsFromTool();
    }
}

QWidget* PropertyInspectorPanel::createEmptyPage()
{
    auto* page = new QWidget(m_pages);
    page->setStyleSheet(QStringLiteral("background-color: #303030;"));
    return page;
}

QWidget* PropertyInspectorPanel::createMovePage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    layout->addWidget(createSectionTitle(QStringLiteral("移动工具 (V)"), page));

    auto* autoRow = new QHBoxLayout();
    autoRow->setSpacing(6);
    m_moveAutoSelectCheck = new QCheckBox(QStringLiteral("自动选择"), page);
    m_moveAutoSelectCheck->setObjectName(QStringLiteral("moveAutoSelectCheck"));
    m_moveAutoSelectCheck->setChecked(true);
    m_moveAutoSelectTargetCombo = new QComboBox(page);
    m_moveAutoSelectTargetCombo->setObjectName(QStringLiteral("moveAutoSelectTargetCombo"));
    m_moveAutoSelectTargetCombo->addItems({QStringLiteral("图层"), QStringLiteral("组")});
    autoRow->addWidget(m_moveAutoSelectCheck);
    autoRow->addWidget(m_moveAutoSelectTargetCombo, 1);
    layout->addLayout(autoRow);

    m_moveShowBoundsCheck = new QCheckBox(QStringLiteral("显示变换边界框"), page);
    m_moveShowBoundsCheck->setObjectName(QStringLiteral("moveShowBoundsCheck"));
    m_moveShowBoundsCheck->setToolTip(QStringLiteral("显示活动图层/组外接边界框，点击控制柄可快速进入自由变换"));

    m_moveSnapGuidesCheck = new QCheckBox(QStringLiteral("对齐参考线 (智能吸附)"), page);
    m_moveSnapGuidesCheck->setObjectName(QStringLiteral("moveSnapGuidesCheck"));
    m_moveSnapGuidesCheck->setChecked(true);

    layout->addWidget(m_moveShowBoundsCheck);
    layout->addWidget(m_moveSnapGuidesCheck);

    // 精确偏移量 (X / Y)
    auto* offsetTitle = new QLabel(QStringLiteral("图层/组位置偏移"), page);
    offsetTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; font-weight: 500; padding-top: 2px;"));
    layout->addWidget(offsetTitle);

    auto* offGrid = new QGridLayout();
    offGrid->setHorizontalSpacing(6);
    offGrid->setVerticalSpacing(6);
    auto makeLbl = [page](const QString& t) {
        auto* l = new QLabel(t, page);
        l->setStyleSheet(QStringLiteral("color: #B8B8B8; font-size: 12px;"));
        return l;
    };
    m_moveOffsetXSpin = new QSpinBox(page);
    m_moveOffsetXSpin->setObjectName(QStringLiteral("moveOffsetXSpin"));
    m_moveOffsetXSpin->setRange(-65536, 65536);
    m_moveOffsetXSpin->setSuffix(QStringLiteral(" px"));

    m_moveOffsetYSpin = new QSpinBox(page);
    m_moveOffsetYSpin->setObjectName(QStringLiteral("moveOffsetYSpin"));
    m_moveOffsetYSpin->setRange(-65536, 65536);
    m_moveOffsetYSpin->setSuffix(QStringLiteral(" px"));

    offGrid->addWidget(makeLbl(QStringLiteral("X:")), 0, 0);
    offGrid->addWidget(m_moveOffsetXSpin, 0, 1);
    offGrid->addWidget(makeLbl(QStringLiteral("Y:")), 1, 0);
    offGrid->addWidget(m_moveOffsetYSpin, 1, 1);
    offGrid->setColumnStretch(1, 1);
    layout->addLayout(offGrid);

    // 画布对齐快捷操作（与 PS 移动工具顶部选项栏一致）
    auto* alignTitle = new QLabel(QStringLiteral("画布对齐"), page);
    alignTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; font-weight: 500; padding-top: 2px;"));
    layout->addWidget(alignTitle);

    auto* alignGrid = new QGridLayout();
    alignGrid->setHorizontalSpacing(5);
    alignGrid->setVerticalSpacing(5);

    struct AlignSpec {
        const char* label;
        const char* objName;
        doc::CanvasAlignMode mode;
    };
    const AlignSpec alignSpecs[6] = {
        {"左对齐", "alignLeftButton", doc::CanvasAlignMode::Left},
        {"水平居中", "alignHCenterButton", doc::CanvasAlignMode::HCenter},
        {"右对齐", "alignRightButton", doc::CanvasAlignMode::Right},
        {"顶对齐", "alignTopButton", doc::CanvasAlignMode::Top},
        {"垂直居中", "alignVCenterButton", doc::CanvasAlignMode::VCenter},
        {"底对齐", "alignBottomButton", doc::CanvasAlignMode::Bottom},
    };
    for (int i = 0; i < 6; ++i) {
        auto* btn = new QPushButton(QString::fromUtf8(alignSpecs[i].label), page);
        btn->setObjectName(QString::fromLatin1(alignSpecs[i].objName));
        btn->setProperty("role", QStringLiteral("inspectorSecondary"));
        btn->setCursor(Qt::PointingHandCursor);
        const doc::CanvasAlignMode mode = alignSpecs[i].mode;
        connect(btn, &QPushButton::clicked, this, [this, mode]() {
            if (m_document) {
                m_document->alignActiveNodeToCanvas(mode);
            }
        });
        m_moveAlignBtns[i] = btn;
        alignGrid->addWidget(btn, i / 3, i % 3);
    }
    layout->addLayout(alignGrid);

    auto* moveHint = new QLabel(
        QStringLiteral("拖拽移动图层/组；Shift 锁轴；Ctrl 临时切换自动选择；Alt+拖拽复制移动；方向键 1px / Shift+方向键 10px；有选区时移动选区像素。"),
        page);
    moveHint->setWordWrap(true);
    moveHint->setStyleSheet(QStringLiteral("color: #969696; font-size: 11px; background: transparent;"));
    layout->addWidget(moveHint);

    connect(m_moveAutoSelectCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingMove && m_moveTool) {
            m_moveTool->setAutoSelect(checked);
        }
        m_moveAutoSelectTargetCombo->setEnabled(checked);
    });
    connect(m_moveAutoSelectTargetCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingMove && m_moveTool) {
            m_moveTool->setAutoSelectTarget(static_cast<MoveAutoSelectTarget>(idx));
        }
    });
    connect(m_moveShowBoundsCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingMove && m_moveTool) {
            m_moveTool->setShowTransformControls(checked);
        }
    });
    connect(m_moveSnapGuidesCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingMove && m_moveTool) {
            m_moveTool->setSnapGuides(checked);
        }
    });

    auto applyOffsetSpins = [this]() {
        if (m_syncingMove || !m_document) {
            return;
        }
        auto node = m_document->activeTargetNode();
        if (!node || !m_document->canMoveNode(node->id())) {
            return;
        }
        const QPoint targetOff(m_moveOffsetXSpin->value(), m_moveOffsetYSpin->value());
        if (targetOff != node->offset()) {
            m_document->commitNodeOffset(node->id(), node->offset(), targetOff, QStringLiteral("调整位置偏移"));
        }
    };
    connect(m_moveOffsetXSpin, &QSpinBox::editingFinished, this, applyOffsetSpins);
    connect(m_moveOffsetYSpin, &QSpinBox::editingFinished, this, applyOffsetSpins);

    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createLassoPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    layout->addWidget(createSectionTitle(QStringLiteral("套索工具 (L)"), page));

    auto* modeLabel = new QLabel(QStringLiteral("套索模式"), page);
    modeLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_lassoModeCombo = new QComboBox(page);
    m_lassoModeCombo->setObjectName(QStringLiteral("lassoModeCombo"));
    m_lassoModeCombo->addItems({
        QStringLiteral("自由套索"),
        QStringLiteral("多边形套索"),
        QStringLiteral("磁性套索 (边缘吸附)"),
    });
    layout->addWidget(modeLabel);
    layout->addWidget(m_lassoModeCombo);

    auto* combineLabel = new QLabel(QStringLiteral("选区布尔运算"), page);
    combineLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_lassoCombineCombo = new QComboBox(page);
    m_lassoCombineCombo->setObjectName(QStringLiteral("lassoCombineCombo"));
    m_lassoCombineCombo->addItems({
        QStringLiteral("新选区"),
        QStringLiteral("添加到选区 (Shift)"),
        QStringLiteral("从选区减去 (Alt)"),
        QStringLiteral("与选区交叉 (Shift+Alt)"),
    });
    layout->addWidget(combineLabel);
    layout->addWidget(m_lassoCombineCombo);

    auto* featherTop = new QHBoxLayout();
    featherTop->setContentsMargins(0, 0, 0, 0);
    auto* featherTitle = new QLabel(QStringLiteral("羽化半径"), page);
    featherTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_lassoFeatherValueLabel = new QLabel(QStringLiteral("0 px"), page);
    m_lassoFeatherValueLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
    featherTop->addWidget(featherTitle);
    featherTop->addStretch(1);
    featherTop->addWidget(m_lassoFeatherValueLabel);
    layout->addLayout(featherTop);

    m_lassoFeatherSlider = new QSlider(Qt::Horizontal, page);
    m_lassoFeatherSlider->setObjectName(QStringLiteral("lassoFeatherSlider"));
    m_lassoFeatherSlider->setRange(0, 50);
    m_lassoFeatherSlider->setValue(0);
    layout->addWidget(m_lassoFeatherSlider);

    m_lassoAntiAliasCheck = new QCheckBox(QStringLiteral("消除锯齿 (4×4 超采样)"), page);
    m_lassoAntiAliasCheck->setObjectName(QStringLiteral("lassoAntiAliasCheck"));
    m_lassoAntiAliasCheck->setChecked(true);
    layout->addWidget(m_lassoAntiAliasCheck);

    auto* hintLabel = new QLabel(
        QStringLiteral("多边形/磁性：单击落点，双击或 Enter 闭合，Backspace 退点，Esc 取消。"),
        page);
    hintLabel->setWordWrap(true);
    hintLabel->setStyleSheet(QStringLiteral("color: #969696; font-size: 11px; background: transparent;"));
    layout->addWidget(hintLabel);

    // PS 选区成层与像素自由变换操作区
    auto* opsTitle = new QLabel(QStringLiteral("选区图层与像素变换"), page);
    opsTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; font-weight: 500; padding-top: 2px;"));
    layout->addWidget(opsTitle);

    auto* psOpsGrid = new QGridLayout();
    psOpsGrid->setHorizontalSpacing(6);
    psOpsGrid->setVerticalSpacing(6);

    m_lassoCopyLayerBtn = new QPushButton(QStringLiteral("拷贝图层"), page);
    m_lassoCopyLayerBtn->setObjectName(QStringLiteral("lassoLayerViaCopyButton"));
    m_lassoCopyLayerBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoCopyLayerBtn->setToolTip(QStringLiteral("通过拷贝的图层 (Ctrl+J)：将选区像素复制到新建图层"));
    m_lassoCopyLayerBtn->setCursor(Qt::PointingHandCursor);

    m_lassoCutLayerBtn = new QPushButton(QStringLiteral("剪切图层"), page);
    m_lassoCutLayerBtn->setObjectName(QStringLiteral("lassoLayerViaCutButton"));
    m_lassoCutLayerBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoCutLayerBtn->setToolTip(QStringLiteral("通过剪切的图层 (Ctrl+Shift+J)：将选区像素剪切至新建图层"));
    m_lassoCutLayerBtn->setCursor(Qt::PointingHandCursor);

    m_lassoFreeTransformBtn = new QPushButton(QStringLiteral("自由变换"), page);
    m_lassoFreeTransformBtn->setObjectName(QStringLiteral("lassoFreeTransformButton"));
    m_lassoFreeTransformBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoFreeTransformBtn->setCheckable(true);
    m_lassoFreeTransformBtn->setToolTip(QStringLiteral("自由变换像素 (Ctrl+T)：对选区内像素或整层执行缩放、旋转、移动与扭曲"));
    m_lassoFreeTransformBtn->setCursor(Qt::PointingHandCursor);

    psOpsGrid->addWidget(m_lassoCopyLayerBtn, 0, 0);
    psOpsGrid->addWidget(m_lassoCutLayerBtn, 0, 1);
    psOpsGrid->addWidget(m_lassoFreeTransformBtn, 1, 0, 1, 2);
    layout->addLayout(psOpsGrid);

    // PS「变换选区」操作区（仅变换选区轮廓，完全不修改图像像素）
    auto* selTfTitle = new QLabel(QStringLiteral("变换选区 (仅选区轮廓)"), page);
    selTfTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; font-weight: 500; padding-top: 2px;"));
    layout->addWidget(selTfTitle);

    auto* selTfRow = new QHBoxLayout();
    selTfRow->setSpacing(6);

    m_lassoSelFreeTransformBtn = new QPushButton(QStringLiteral("自由变换选区"), page);
    m_lassoSelFreeTransformBtn->setObjectName(QStringLiteral("lassoSelectionFreeTransformButton"));
    m_lassoSelFreeTransformBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoSelFreeTransformBtn->setCheckable(true);
    m_lassoSelFreeTransformBtn->setToolTip(QStringLiteral("变换选区 -> 自由变换：缩放、旋转、移动或斜切选区轮廓，不改变图层像素"));
    m_lassoSelFreeTransformBtn->setCursor(Qt::PointingHandCursor);

    m_lassoDistortBtn = new QPushButton(QStringLiteral("扭曲"), page);
    m_lassoDistortBtn->setObjectName(QStringLiteral("lassoDistortButton"));
    m_lassoDistortBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoDistortBtn->setCheckable(true);
    m_lassoDistortBtn->setToolTip(QStringLiteral("变换选区 -> 扭曲：四点透视自由拖拽选区轮廓，不改变图层像素"));
    m_lassoDistortBtn->setCursor(Qt::PointingHandCursor);

    selTfRow->addWidget(m_lassoSelFreeTransformBtn, 1);
    selTfRow->addWidget(m_lassoDistortBtn, 1);
    layout->addLayout(selTfRow);

    // 交互式「扭曲 / 自由变换」上下文确认栏（仅在变换进行中显示）
    m_lassoTransformBar = new QWidget(page);
    m_lassoTransformBar->setObjectName(QStringLiteral("lassoTransformBar"));
    m_lassoTransformBar->setAttribute(Qt::WA_StyledBackground, true);
    m_lassoTransformBar->setMinimumWidth(0);
    auto* tfLayout = new QVBoxLayout(m_lassoTransformBar);
    tfLayout->setContentsMargins(7, 6, 7, 6);
    tfLayout->setSpacing(5);

    m_lassoTransformStatusLabel = new QLabel(QStringLiteral("正在变换..."), m_lassoTransformBar);
    m_lassoTransformStatusLabel->setWordWrap(true);
    m_lassoTransformStatusLabel->setMinimumWidth(0);
    m_lassoTransformStatusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_lassoTransformStatusLabel->setStyleSheet(QStringLiteral("color: #9BD0FF; font-size: 11px; font-weight: 600; background: transparent;"));
    tfLayout->addWidget(m_lassoTransformStatusLabel);

    auto* tfCommitBtn = new QPushButton(QStringLiteral("确认变换 (Enter)"), m_lassoTransformBar);
    tfCommitBtn->setObjectName(QStringLiteral("lassoTransformCommitButton"));
    tfCommitBtn->setProperty("role", QStringLiteral("inspectorAction"));
    tfCommitBtn->setCursor(Qt::PointingHandCursor);
    tfLayout->addWidget(tfCommitBtn);

    auto* tfSubRow = new QHBoxLayout();
    tfSubRow->setSpacing(5);
    auto* tfResetBtn = new QPushButton(QStringLiteral("重置"), m_lassoTransformBar);
    tfResetBtn->setObjectName(QStringLiteral("lassoTransformResetButton"));
    tfResetBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    tfResetBtn->setCursor(Qt::PointingHandCursor);

    auto* tfCancelBtn = new QPushButton(QStringLiteral("取消 (Esc)"), m_lassoTransformBar);
    tfCancelBtn->setObjectName(QStringLiteral("lassoTransformCancelButton"));
    tfCancelBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    tfCancelBtn->setCursor(Qt::PointingHandCursor);

    tfSubRow->addWidget(tfResetBtn, 1);
    tfSubRow->addWidget(tfCancelBtn, 1);
    tfLayout->addLayout(tfSubRow);
    m_lassoTransformBar->setVisible(false);
    layout->addWidget(m_lassoTransformBar);

    auto* actionRow1 = new QHBoxLayout();
    actionRow1->setSpacing(4);
    m_lassoSelectAllBtn = new QPushButton(QStringLiteral("全选"), page);
    m_lassoSelectAllBtn->setObjectName(QStringLiteral("lassoSelectAllButton"));
    m_lassoSelectAllBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoSelectAllBtn->setCursor(Qt::PointingHandCursor);

    m_lassoInvertBtn = new QPushButton(QStringLiteral("反选"), page);
    m_lassoInvertBtn->setObjectName(QStringLiteral("lassoInvertButton"));
    m_lassoInvertBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoInvertBtn->setCursor(Qt::PointingHandCursor);

    m_lassoDeselectBtn = new QPushButton(QStringLiteral("取消选择"), page);
    m_lassoDeselectBtn->setObjectName(QStringLiteral("lassoDeselectButton"));
    m_lassoDeselectBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoDeselectBtn->setCursor(Qt::PointingHandCursor);

    actionRow1->addWidget(m_lassoSelectAllBtn, 1);
    actionRow1->addWidget(m_lassoInvertBtn, 1);
    actionRow1->addWidget(m_lassoDeselectBtn, 1);
    layout->addLayout(actionRow1);

    m_lassoColorRangeBtn = new QPushButton(QStringLiteral("色彩范围..."), page);
    m_lassoColorRangeBtn->setObjectName(QStringLiteral("lassoColorRangeButton"));
    m_lassoColorRangeBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_lassoColorRangeBtn->setToolTip(QStringLiteral("按颜色/影调精准生成选区（选择 -> 色彩范围）"));
    m_lassoColorRangeBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_lassoColorRangeBtn);

    m_lassoClearPixelsBtn = new QPushButton(QStringLiteral("清除选区像素 (Del)"), page);
    m_lassoClearPixelsBtn->setObjectName(QStringLiteral("lassoClearPixelsButton"));
    m_lassoClearPixelsBtn->setProperty("role", QStringLiteral("inspectorAction"));
    m_lassoClearPixelsBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_lassoClearPixelsBtn);

    connect(m_lassoModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingLasso && m_lassoTool) {
            m_lassoTool->setMode(static_cast<LassoMode>(idx));
        }
    });
    connect(m_lassoCombineCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingLasso && m_lassoTool) {
            m_lassoTool->setCombineMode(static_cast<algo::SelectionCombineMode>(idx));
        }
    });
    connect(m_lassoFeatherSlider, &QSlider::valueChanged, this, [this](int val) {
        m_lassoFeatherValueLabel->setText(QStringLiteral("%1 px").arg(val));
        if (!m_syncingLasso && m_lassoTool) {
            m_lassoTool->setFeatherRadius(val);
        }
    });
    connect(m_lassoAntiAliasCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingLasso && m_lassoTool) {
            m_lassoTool->setAntiAlias(checked);
        }
    });

    connect(m_lassoCopyLayerBtn, &QPushButton::clicked, this, [this]() {
        if (m_document) {
            m_document->layerViaCopy();
        }
    });
    connect(m_lassoCutLayerBtn, &QPushButton::clicked, this, [this]() {
        if (m_document) {
            m_document->layerViaCut();
        }
    });
    connect(m_lassoSelFreeTransformBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::lassoSelectionFreeTransformRequested);
    connect(m_lassoDistortBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::lassoDistortRequested);
    connect(m_lassoFreeTransformBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::lassoFreeTransformRequested);
    connect(tfCommitBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::lassoTransformCommitRequested);
    connect(tfResetBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::lassoTransformResetRequested);
    connect(tfCancelBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::lassoTransformCancelRequested);

    connect(m_lassoSelectAllBtn, &QPushButton::clicked, this, [this]() {
        if (m_document) {
            m_document->selectAll();
        }
    });
    connect(m_lassoInvertBtn, &QPushButton::clicked, this, [this]() {
        if (m_document) {
            m_document->invertSelection();
        }
    });
    connect(m_lassoDeselectBtn, &QPushButton::clicked, this, [this]() {
        if (m_document) {
            m_document->deselect();
        }
    });
    connect(m_lassoColorRangeBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::colorRangeRequested);
    connect(m_lassoClearPixelsBtn, &QPushButton::clicked, this, [this]() {
        if (m_document) {
            m_document->clearSelectedPixelsOnActiveLayer();
        }
    });

    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createCropPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    layout->addWidget(createSectionTitle(QStringLiteral("裁剪工具 (C)"), page));

    auto* ratioLabel = new QLabel(QStringLiteral("宽高比约束"), page);
    ratioLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_cropAspectCombo = new QComboBox(page);
    m_cropAspectCombo->setObjectName(QStringLiteral("cropAspectCombo"));
    m_cropAspectCombo->addItems({
        QStringLiteral("自由比例"),
        QStringLiteral("原始比例"),
        QStringLiteral("1 : 1 (正方形)"),
        QStringLiteral("4 : 3"),
        QStringLiteral("3 : 2"),
        QStringLiteral("16 : 9"),
    });
    layout->addWidget(ratioLabel);
    layout->addWidget(m_cropAspectCombo);

    auto* rectGrid = new QGridLayout();
    rectGrid->setHorizontalSpacing(6);
    rectGrid->setVerticalSpacing(6);

    auto makeSpin = [page](const QString& objName, int minV, int maxV, int initV) {
        auto* s = new QSpinBox(page);
        s->setObjectName(objName);
        s->setRange(minV, maxV);
        s->setValue(initV);
        return s;
    };

    m_cropXSpin = makeSpin(QStringLiteral("cropXSpin"), -32768, 32768, 0);
    m_cropYSpin = makeSpin(QStringLiteral("cropYSpin"), -32768, 32768, 0);
    m_cropWSpin = makeSpin(QStringLiteral("cropWSpin"), 1, 65536, 1600);
    m_cropHSpin = makeSpin(QStringLiteral("cropHSpin"), 1, 65536, 1200);

    auto makeFieldLabel = [page](const QString& txt) {
        auto* lbl = new QLabel(txt, page);
        lbl->setStyleSheet(QStringLiteral("color: #B8B8B8; font-size: 12px;"));
        return lbl;
    };

    rectGrid->addWidget(makeFieldLabel(QStringLiteral("X:")), 0, 0);
    rectGrid->addWidget(m_cropXSpin, 0, 1);
    rectGrid->addWidget(makeFieldLabel(QStringLiteral("Y:")), 1, 0);
    rectGrid->addWidget(m_cropYSpin, 1, 1);
    rectGrid->addWidget(makeFieldLabel(QStringLiteral("宽:")), 2, 0);
    rectGrid->addWidget(m_cropWSpin, 2, 1);
    rectGrid->addWidget(makeFieldLabel(QStringLiteral("高:")), 3, 0);
    rectGrid->addWidget(m_cropHSpin, 3, 1);
    rectGrid->setColumnStretch(1, 1);
    layout->addLayout(rectGrid);

    m_cropDeletePixelsCheck = new QCheckBox(QStringLiteral("删除裁剪的像素"), page);
    m_cropDeletePixelsCheck->setObjectName(QStringLiteral("cropDeletePixelsCheck"));
    m_cropDeletePixelsCheck->setToolTip(QStringLiteral("不勾选时与 PS 非破坏性裁剪一致，仅缩小画布并保留外部像素"));
    m_cropDeletePixelsCheck->setChecked(false);

    m_cropThirdsCheck = new QCheckBox(QStringLiteral("显示三分法网格"), page);
    m_cropThirdsCheck->setObjectName(QStringLiteral("cropThirdsCheck"));
    m_cropThirdsCheck->setChecked(true);

    layout->addWidget(m_cropDeletePixelsCheck);
    layout->addWidget(m_cropThirdsCheck);

    auto* commitBtn = new QPushButton(QStringLiteral("确认裁剪 (Enter)"), page);
    commitBtn->setObjectName(QStringLiteral("cropCommitButton"));
    commitBtn->setProperty("role", QStringLiteral("inspectorAction"));
    commitBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(commitBtn);

    auto* subBtnRow = new QHBoxLayout();
    subBtnRow->setSpacing(6);
    auto* resetBtn = new QPushButton(QStringLiteral("重置"), page);
    resetBtn->setObjectName(QStringLiteral("cropResetButton"));
    resetBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    resetBtn->setCursor(Qt::PointingHandCursor);

    auto* cancelBtn = new QPushButton(QStringLiteral("取消 (Esc)"), page);
    cancelBtn->setObjectName(QStringLiteral("cropCancelButton"));
    cancelBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    cancelBtn->setCursor(Qt::PointingHandCursor);

    subBtnRow->addWidget(resetBtn, 1);
    subBtnRow->addWidget(cancelBtn, 1);
    layout->addLayout(subBtnRow);

    auto pushSpinsToTool = [this]() {
        if (m_syncingCrop || !m_cropTool) {
            return;
        }
        m_cropTool->setCropRect(QRect(
            m_cropXSpin->value(),
            m_cropYSpin->value(),
            m_cropWSpin->value(),
            m_cropHSpin->value()));
    };

    connect(m_cropXSpin, qOverload<int>(&QSpinBox::valueChanged), this, pushSpinsToTool);
    connect(m_cropYSpin, qOverload<int>(&QSpinBox::valueChanged), this, pushSpinsToTool);
    connect(m_cropWSpin, qOverload<int>(&QSpinBox::valueChanged), this, pushSpinsToTool);
    connect(m_cropHSpin, qOverload<int>(&QSpinBox::valueChanged), this, pushSpinsToTool);

    connect(m_cropAspectCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingCrop && m_cropTool) {
            m_cropTool->setAspectMode(static_cast<CropAspectMode>(idx));
        }
    });
    connect(m_cropDeletePixelsCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_cropTool) {
            m_cropTool->setDeleteCroppedPixels(checked);
        }
    });
    connect(m_cropThirdsCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_cropTool) {
            m_cropTool->setShowRuleOfThirds(checked);
        }
    });

    connect(commitBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::cropCommitRequested);
    connect(resetBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::cropResetRequested);
    connect(cancelBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::cropCancelRequested);

    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createCloneStampPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    layout->addWidget(createSectionTitle(QStringLiteral("仿制图章 (S)"), page));

    auto addBoundSlider = [&](const QString& titleText,
                              const QString& objName,
                              int minV,
                              int maxV,
                              int initV,
                              const QString& suffix,
                              QSlider*& sliderOut,
                              QLabel*& valueOut) {
        auto* topRow = new QHBoxLayout();
        topRow->setContentsMargins(0, 0, 0, 0);
        auto* title = new QLabel(titleText, page);
        title->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
        valueOut = new QLabel(QStringLiteral("%1%2").arg(initV).arg(suffix), page);
        valueOut->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
        topRow->addWidget(title);
        topRow->addStretch(1);
        topRow->addWidget(valueOut);
        layout->addLayout(topRow);

        sliderOut = new QSlider(Qt::Horizontal, page);
        sliderOut->setObjectName(objName);
        sliderOut->setRange(minV, maxV);
        sliderOut->setValue(initV);
        layout->addWidget(sliderOut);
    };

    addBoundSlider(QStringLiteral("笔刷大小"), QStringLiteral("cloneSizeSlider"), 1, 500, 36, QStringLiteral(" px"), m_cloneSizeSlider, m_cloneSizeValueLabel);
    addBoundSlider(QStringLiteral("硬度"), QStringLiteral("cloneHardnessSlider"), 0, 100, 60, QStringLiteral("%"), m_cloneHardnessSlider, m_cloneHardnessValueLabel);
    addBoundSlider(QStringLiteral("不透明度"), QStringLiteral("cloneOpacitySlider"), 1, 100, 100, QStringLiteral("%"), m_cloneOpacitySlider, m_cloneOpacityValueLabel);
    addBoundSlider(QStringLiteral("流量"), QStringLiteral("cloneFlowSlider"), 1, 100, 100, QStringLiteral("%"), m_cloneFlowSlider, m_cloneFlowValueLabel);
    addBoundSlider(QStringLiteral("间距"), QStringLiteral("cloneSpacingSlider"), 1, 100, 20, QStringLiteral("%"), m_cloneSpacingSlider, m_cloneSpacingValueLabel);

    m_cloneAlignedCheck = new QCheckBox(QStringLiteral("对齐取样源 (Alt+点击)"), page);
    m_cloneAlignedCheck->setObjectName(QStringLiteral("cloneAlignedCheck"));
    m_cloneAlignedCheck->setChecked(true);
    layout->addWidget(m_cloneAlignedCheck);

    m_cloneShowOverlayCheck = new QCheckBox(QStringLiteral("显示源纹理叠加预览"), page);
    m_cloneShowOverlayCheck->setObjectName(QStringLiteral("cloneShowOverlayCheck"));
    m_cloneShowOverlayCheck->setChecked(true);
    layout->addWidget(m_cloneShowOverlayCheck);

    auto* sampleLabel = new QLabel(QStringLiteral("取样范围"), page);
    sampleLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_cloneSampleScopeCombo = new QComboBox(page);
    m_cloneSampleScopeCombo->setObjectName(QStringLiteral("cloneSampleScopeCombo"));
    m_cloneSampleScopeCombo->addItems({
        QStringLiteral("当前图层"),
        QStringLiteral("当前和下方图层"),
        QStringLiteral("所有图层"),
    });
    layout->addWidget(sampleLabel);
    layout->addWidget(m_cloneSampleScopeCombo);

    auto* blendLabel = new QLabel(QStringLiteral("混合模式"), page);
    blendLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_cloneBlendModeCombo = new QComboBox(page);
    m_cloneBlendModeCombo->setObjectName(QStringLiteral("cloneBlendModeCombo"));
    for (const auto& e : kLayerBlendEntries) {
        m_cloneBlendModeCombo->addItem(QString::fromUtf8(e.label));
    }
    layout->addWidget(blendLabel);
    layout->addWidget(m_cloneBlendModeCombo);

    auto* hintLbl = new QLabel(
        QStringLiteral("Alt+点击定义取样源；[ / ] 调大小，Shift+[ / ] 调硬度；Shift+点击直线仿制；新建空层配合「当前和下方图层」可非破坏性修复。"),
        page);
    hintLbl->setWordWrap(true);
    hintLbl->setStyleSheet(QStringLiteral("color: #969696; font-size: 11px; background: transparent;"));
    layout->addWidget(hintLbl);

    connect(m_cloneSizeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_cloneSizeValueLabel->setText(QStringLiteral("%1 px").arg(val));
        if (!m_syncingClone && m_cloneStampTool) {
            m_cloneStampTool->setDiameter(val);
        }
    });
    connect(m_cloneHardnessSlider, &QSlider::valueChanged, this, [this](int val) {
        m_cloneHardnessValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingClone && m_cloneStampTool) {
            m_cloneStampTool->setHardness(val);
        }
    });
    connect(m_cloneOpacitySlider, &QSlider::valueChanged, this, [this](int val) {
        m_cloneOpacityValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingClone && m_cloneStampTool) {
            m_cloneStampTool->setOpacity(val);
        }
    });
    connect(m_cloneFlowSlider, &QSlider::valueChanged, this, [this](int val) {
        m_cloneFlowValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingClone && m_cloneStampTool) {
            m_cloneStampTool->setFlow(val);
        }
    });
    connect(m_cloneSpacingSlider, &QSlider::valueChanged, this, [this](int val) {
        m_cloneSpacingValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingClone && m_cloneStampTool) {
            m_cloneStampTool->setSpacing(val);
        }
    });
    connect(m_cloneAlignedCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingClone && m_cloneStampTool) {
            m_cloneStampTool->setAligned(checked);
        }
    });
    connect(m_cloneShowOverlayCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingClone && m_cloneStampTool) {
            m_cloneStampTool->setShowSourceOverlay(checked);
        }
    });
    connect(m_cloneSampleScopeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingClone && m_cloneStampTool) {
            m_cloneStampTool->setSampleScope(static_cast<doc::SampleScope>(idx));
        }
    });
    connect(m_cloneBlendModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingClone && m_cloneStampTool && idx >= 0 && idx < static_cast<int>(std::size(kLayerBlendEntries))) {
            m_cloneStampTool->setBlendMode(kLayerBlendEntries[idx].mode);
        }
    });

    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createSpotHealingPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    layout->addWidget(createSectionTitle(QStringLiteral("污点修复画笔 (J)"), page));

    auto addBoundSlider = [&](const QString& titleText,
                              const QString& objName,
                              int minV,
                              int maxV,
                              int initV,
                              const QString& suffix,
                              QSlider*& sliderOut,
                              QLabel*& valueOut) {
        auto* topRow = new QHBoxLayout();
        topRow->setContentsMargins(0, 0, 0, 0);
        auto* title = new QLabel(titleText, page);
        title->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
        valueOut = new QLabel(QStringLiteral("%1%2").arg(initV).arg(suffix), page);
        valueOut->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
        topRow->addWidget(title);
        topRow->addStretch(1);
        topRow->addWidget(valueOut);
        layout->addLayout(topRow);

        sliderOut = new QSlider(Qt::Horizontal, page);
        sliderOut->setObjectName(objName);
        sliderOut->setRange(minV, maxV);
        sliderOut->setValue(initV);
        layout->addWidget(sliderOut);
    };

    addBoundSlider(QStringLiteral("笔刷大小"), QStringLiteral("healingSizeSlider"), 1, 500, 36, QStringLiteral(" px"), m_healingSizeSlider, m_healingSizeValueLabel);
    addBoundSlider(QStringLiteral("硬度"), QStringLiteral("healingHardnessSlider"), 0, 100, 70, QStringLiteral("%"), m_healingHardnessSlider, m_healingHardnessValueLabel);
    addBoundSlider(QStringLiteral("不透明度"), QStringLiteral("healingOpacitySlider"), 1, 100, 100, QStringLiteral("%"), m_healingOpacitySlider, m_healingOpacityValueLabel);
    addBoundSlider(QStringLiteral("间距"), QStringLiteral("healingSpacingSlider"), 1, 100, 20, QStringLiteral("%"), m_healingSpacingSlider, m_healingSpacingValueLabel);

    auto* modeLabel = new QLabel(QStringLiteral("融合模式"), page);
    modeLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_healingModeCombo = new QComboBox(page);
    m_healingModeCombo->setObjectName(QStringLiteral("healingModeCombo"));
    m_healingModeCombo->addItems({
        QStringLiteral("内容识别 (PatchMatch + 泊松)"),
        QStringLiteral("近似匹配"),
        QStringLiteral("创建纹理"),
    });
    layout->addWidget(modeLabel);
    layout->addWidget(m_healingModeCombo);

    auto* blendLabel = new QLabel(QStringLiteral("混合模式"), page);
    blendLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_healingBlendModeCombo = new QComboBox(page);
    m_healingBlendModeCombo->setObjectName(QStringLiteral("healingBlendModeCombo"));
    for (const auto& e : kLayerBlendEntries) {
        m_healingBlendModeCombo->addItem(QString::fromUtf8(e.label));
    }
    layout->addWidget(blendLabel);
    layout->addWidget(m_healingBlendModeCombo);

    m_healingSampleAllLayersCheck = new QCheckBox(QStringLiteral("对所有图层取样"), page);
    m_healingSampleAllLayersCheck->setObjectName(QStringLiteral("healingSampleAllLayersCheck"));
    m_healingSampleAllLayersCheck->setToolTip(QStringLiteral("勾选后可在上方新建空白图层上非破坏性修复底层书画污点"));
    m_healingSampleAllLayersCheck->setChecked(false);
    layout->addWidget(m_healingSampleAllLayersCheck);

    auto* hintLbl = new QLabel(
        QStringLiteral("直接涂抹污点/虫蛀/折痕，松手自动修复；[ / ] 调大小，Shift+[ / ] 调硬度；Shift+点击直线修复，右键/Esc 取消。"),
        page);
    hintLbl->setWordWrap(true);
    hintLbl->setStyleSheet(QStringLiteral("color: #969696; font-size: 11px; background: transparent;"));
    layout->addWidget(hintLbl);

    connect(m_healingSizeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_healingSizeValueLabel->setText(QStringLiteral("%1 px").arg(val));
        if (!m_syncingHealing && m_spotHealingTool) {
            m_spotHealingTool->setDiameter(val);
        }
    });
    connect(m_healingHardnessSlider, &QSlider::valueChanged, this, [this](int val) {
        m_healingHardnessValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingHealing && m_spotHealingTool) {
            m_spotHealingTool->setHardness(val);
        }
    });
    connect(m_healingOpacitySlider, &QSlider::valueChanged, this, [this](int val) {
        m_healingOpacityValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingHealing && m_spotHealingTool) {
            m_spotHealingTool->setOpacity(val);
        }
    });
    connect(m_healingSpacingSlider, &QSlider::valueChanged, this, [this](int val) {
        m_healingSpacingValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingHealing && m_spotHealingTool) {
            m_spotHealingTool->setSpacing(val);
        }
    });
    connect(m_healingModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingHealing && m_spotHealingTool) {
            m_spotHealingTool->setHealingMode(static_cast<algo::SpotHealingMode>(idx));
        }
    });
    connect(m_healingBlendModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingHealing && m_spotHealingTool && idx >= 0 && idx < static_cast<int>(std::size(kLayerBlendEntries))) {
            m_spotHealingTool->setBlendMode(kLayerBlendEntries[idx].mode);
        }
    });
    connect(m_healingSampleAllLayersCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingHealing && m_spotHealingTool) {
            m_spotHealingTool->setSampleAllLayers(checked);
        }
    });

    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createAiRestorePage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(6);

    layout->addWidget(createSectionTitle(QStringLiteral("自动修复"), page));

    // 当前模型与 API Key 状态卡片 + 快捷配置入口
    m_aiModelStatusLabel = new QLabel(
        QStringLiteral("提示词 VL：doubao-seed-2-1-pro-260915<br/>修复模型：doubao-seedream-5-5-261028<br/>API Key：<span style='color:#E8A860;'>未配置</span>"),
        page);
    m_aiModelStatusLabel->setObjectName(QStringLiteral("aiModelStatusLabel"));
    m_aiModelStatusLabel->setTextFormat(Qt::RichText);
    m_aiModelStatusLabel->setWordWrap(true);
    m_aiModelStatusLabel->setMinimumWidth(0);
    m_aiModelStatusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_aiModelStatusLabel->setStyleSheet(QStringLiteral(
        "color: #CCCCCC; font-size: 11px; background-color: #252525; border: 1px solid #3F3F3F; border-radius: 4px; padding: 4px 6px;"));
    layout->addWidget(m_aiModelStatusLabel);

    auto* settingsBtn = new QPushButton(QStringLiteral("AI 配置..."), page);
    settingsBtn->setObjectName(QStringLiteral("aiOpenSettingsButton"));
    settingsBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    settingsBtn->setToolTip(QStringLiteral("打开 AI 配置窗口设置火山方舟 API Key 与 Seed / Seedream 模型"));
    settingsBtn->setCursor(Qt::PointingHandCursor);
    connect(settingsBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiSettingsRequested);
    layout->addWidget(settingsBtn);

    // 选区方式：默认「框选区域」（适配 Seedream 单图干净编辑），一键切换「涂抹 / 橡皮」精细保护
    auto* modeRow = new QHBoxLayout();
    modeRow->setSpacing(4);
    m_aiBoxModeBtn = new QPushButton(QStringLiteral("框选"), page);
    m_aiBoxModeBtn->setObjectName(QStringLiteral("aiBoxModeButton"));
    m_aiBoxModeBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiBoxModeBtn->setToolTip(QStringLiteral("推荐：拖拽框选修复范围，向 Seedream 发送纯净单图避免标记渗色"));
    m_aiBoxModeBtn->setCheckable(true);
    m_aiBoxModeBtn->setChecked(true);
    m_aiBoxModeBtn->setMinimumWidth(0);
    m_aiBoxModeBtn->setCursor(Qt::PointingHandCursor);

    m_aiPaintModeBtn = new QPushButton(QStringLiteral("涂抹"), page);
    m_aiPaintModeBtn->setObjectName(QStringLiteral("aiPaintModeButton"));
    m_aiPaintModeBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiPaintModeBtn->setToolTip(QStringLiteral("画笔精确涂抹斜向折痕、裂纹或紧邻主体的异形区域"));
    m_aiPaintModeBtn->setCheckable(true);
    m_aiPaintModeBtn->setMinimumWidth(0);
    m_aiPaintModeBtn->setCursor(Qt::PointingHandCursor);

    m_aiEraseModeBtn = new QPushButton(QStringLiteral("橡皮"), page);
    m_aiEraseModeBtn->setObjectName(QStringLiteral("aiEraseModeButton"));
    m_aiEraseModeBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiEraseModeBtn->setToolTip(QStringLiteral("擦除多余涂抹区域（涂抹模式下也可按住 Alt 临时擦除）"));
    m_aiEraseModeBtn->setCheckable(true);
    m_aiEraseModeBtn->setMinimumWidth(0);
    m_aiEraseModeBtn->setCursor(Qt::PointingHandCursor);

    modeRow->addWidget(m_aiBoxModeBtn, 1);
    modeRow->addWidget(m_aiPaintModeBtn, 1);
    modeRow->addWidget(m_aiEraseModeBtn, 1);
    layout->addLayout(modeRow);

    // 涂抹模式专属笔刷大小滑块（框选模式下自动折叠保持界面整洁）
    m_aiBrushControlsWidget = new QWidget(page);
    auto* brushLay = new QVBoxLayout(m_aiBrushControlsWidget);
    brushLay->setContentsMargins(0, 0, 0, 0);
    brushLay->setSpacing(3);
    {
        auto* topRow = new QHBoxLayout();
        topRow->setContentsMargins(0, 0, 0, 0);
        auto* title = new QLabel(QStringLiteral("笔刷大小"), m_aiBrushControlsWidget);
        title->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
        m_aiBrushSizeValueLabel = new QLabel(QStringLiteral("48 px"), m_aiBrushControlsWidget);
        m_aiBrushSizeValueLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
        topRow->addWidget(title);
        topRow->addStretch(1);
        topRow->addWidget(m_aiBrushSizeValueLabel);
        brushLay->addLayout(topRow);

        m_aiBrushSizeSlider = new QSlider(Qt::Horizontal, m_aiBrushControlsWidget);
        m_aiBrushSizeSlider->setObjectName(QStringLiteral("aiBrushSizeSlider"));
        m_aiBrushSizeSlider->setRange(5, 500);
        m_aiBrushSizeSlider->setValue(48);
        brushLay->addWidget(m_aiBrushSizeSlider);
    }
    m_aiBrushControlsWidget->setVisible(false);
    layout->addWidget(m_aiBrushControlsWidget);

    auto* maskActRow = new QHBoxLayout();
    maskActRow->setSpacing(4);
    m_aiLoadSelBtn = new QPushButton(QStringLiteral("载入选区"), page);
    m_aiLoadSelBtn->setObjectName(QStringLiteral("aiLoadSelectionButton"));
    m_aiLoadSelBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiLoadSelBtn->setToolTip(QStringLiteral("将当前套索/色彩范围选区载入为 AI 待修复区域"));
    m_aiLoadSelBtn->setMinimumWidth(0);
    m_aiLoadSelBtn->setCursor(Qt::PointingHandCursor);

    m_aiRestoreLastBtn = new QPushButton(QStringLiteral("恢复上次"), page);
    m_aiRestoreLastBtn->setObjectName(QStringLiteral("aiRestoreLastMaskButton"));
    m_aiRestoreLastBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiRestoreLastBtn->setToolTip(QStringLiteral("恢复上一次修复使用的框选/涂抹区域，方便微调提示词后重试"));
    m_aiRestoreLastBtn->setMinimumWidth(0);
    m_aiRestoreLastBtn->setEnabled(false);
    m_aiRestoreLastBtn->setCursor(Qt::PointingHandCursor);

    m_aiClearMaskBtn = new QPushButton(QStringLiteral("清除"), page);
    m_aiClearMaskBtn->setObjectName(QStringLiteral("aiClearMaskButton"));
    m_aiClearMaskBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiClearMaskBtn->setMinimumWidth(0);
    m_aiClearMaskBtn->setCursor(Qt::PointingHandCursor);

    maskActRow->addWidget(m_aiLoadSelBtn, 1);
    maskActRow->addWidget(m_aiRestoreLastBtn, 1);
    maskActRow->addWidget(m_aiClearMaskBtn, 1);
    layout->addLayout(maskActRow);

    // 修复意图预设（引导 VL 针对去污/折痕/补全生成更精准的无偏置提示词）
    auto* intentLabel = new QLabel(QStringLiteral("修复意图"), page);
    intentLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_aiIntentCombo = new QComboBox(page);
    m_aiIntentCombo->setObjectName(QStringLiteral("aiIntentCombo"));
    m_aiIntentCombo->setMinimumWidth(0);
    m_aiIntentCombo->addItems({
        QStringLiteral("智能修复 (自动识别)"),
        QStringLiteral("去污除斑 (保留纸绢底纹)"),
        QStringLiteral("去折痕/裂纹 (接续原墨线)"),
        QStringLiteral("残缺补全 (画面/书法笔画)"),
    });
    layout->addWidget(intentLabel);
    layout->addWidget(m_aiIntentCombo);

    // 多行修复提示词 + 独立「AI 生成提示词」预览微调入口
    auto* promptHeaderRow = new QHBoxLayout();
    promptHeaderRow->setContentsMargins(0, 0, 0, 0);
    promptHeaderRow->setSpacing(4);
    auto* promptLabel = new QLabel(QStringLiteral("修复提示词"), page);
    promptLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_aiAnalyzePromptBtn = new QPushButton(QStringLiteral("AI 生成提示词"), page);
    m_aiAnalyzePromptBtn->setObjectName(QStringLiteral("aiAnalyzePromptButton"));
    m_aiAnalyzePromptBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiAnalyzePromptBtn->setToolTip(QStringLiteral("先调用 VL 模型结合中景+局部画质生成提示词并填入下方，预览微调后再执行修复"));
    m_aiAnalyzePromptBtn->setCursor(Qt::PointingHandCursor);
    m_aiAnalyzePromptBtn->setStyleSheet(QStringLiteral("padding: 2px 6px; font-size: 11px;"));
    promptHeaderRow->addWidget(promptLabel);
    promptHeaderRow->addStretch(1);
    promptHeaderRow->addWidget(m_aiAnalyzePromptBtn);
    layout->addLayout(promptHeaderRow);

    m_aiPromptEdit = new QPlainTextEdit(page);
    m_aiPromptEdit->setObjectName(QStringLiteral("aiPromptEdit"));
    m_aiPromptEdit->setPlaceholderText(QStringLiteral("留空将自动分析并回显；也可先点「AI 生成提示词」预览微调"));
    m_aiPromptEdit->setFixedHeight(64);
    m_aiPromptEdit->setMinimumWidth(0);
    m_aiPromptEdit->setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background-color: #222222; color: #E6E6E6; border: 1px solid #4A4A4A; "
        "border-radius: 3px; padding: 4px 6px; font-size: 11px; }"
        "QPlainTextEdit:focus { border: 1px solid #5294E2; }"));
    layout->addWidget(m_aiPromptEdit);

    auto* outLabel = new QLabel(QStringLiteral("结果融合方式"), page);
    outLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    m_aiOutputModeCombo = new QComboBox(page);
    m_aiOutputModeCombo->setObjectName(QStringLiteral("aiOutputModeCombo"));
    m_aiOutputModeCombo->setMinimumWidth(0);
    m_aiOutputModeCombo->addItems({
        QStringLiteral("融合到新建图层 (非破坏性)"),
        QStringLiteral("融合到当前图层"),
    });
    layout->addWidget(outLabel);
    layout->addWidget(m_aiOutputModeCombo);

    // 主操作按钮与异步进度
    m_aiRunBtn = new QPushButton(QStringLiteral("执行 AI 修复 (Enter)"), page);
    m_aiRunBtn->setObjectName(QStringLiteral("aiRunRestoreButton"));
    m_aiRunBtn->setProperty("role", QStringLiteral("inspectorAction"));
    m_aiRunBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_aiRunBtn);

    m_aiCancelBtn = new QPushButton(QStringLiteral("取消当前任务 (Esc)"), page);
    m_aiCancelBtn->setObjectName(QStringLiteral("aiCancelRestoreButton"));
    m_aiCancelBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiCancelBtn->setCursor(Qt::PointingHandCursor);
    m_aiCancelBtn->setVisible(false);
    layout->addWidget(m_aiCancelBtn);

    m_aiProgressBar = new QProgressBar(page);
    m_aiProgressBar->setObjectName(QStringLiteral("aiProgressBar"));
    m_aiProgressBar->setRange(0, 100);
    m_aiProgressBar->setValue(0);
    m_aiProgressBar->setTextVisible(false);
    m_aiProgressBar->setFixedHeight(6);
    m_aiProgressBar->setStyleSheet(QStringLiteral(
        "QProgressBar { background: #222222; border: 1px solid #3C3C3C; border-radius: 3px; }"
        "QProgressBar::chunk { background: #4A90D9; border-radius: 2px; }"));
    m_aiProgressBar->setVisible(false);
    layout->addWidget(m_aiProgressBar);

    m_aiStatusLabel = new QLabel(page);
    m_aiStatusLabel->setObjectName(QStringLiteral("aiStatusLabel"));
    m_aiStatusLabel->setWordWrap(true);
    m_aiStatusLabel->setMinimumWidth(0);
    m_aiStatusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_aiStatusLabel->setVisible(false);
    layout->addWidget(m_aiStatusLabel);

    // 结果审阅与局部精修闭环：按住对比原图 + 局部柔边擦回原画（作用于最近一次新建 AI 修复层）
    auto* reviewRow = new QHBoxLayout();
    reviewRow->setSpacing(4);
    m_aiCompareBtn = new QPushButton(QStringLiteral("按住对比原图"), page);
    m_aiCompareBtn->setObjectName(QStringLiteral("aiCompareOriginalButton"));
    m_aiCompareBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiCompareBtn->setToolTip(QStringLiteral("按住按钮（或在画布按住 \\ 键）瞬间隐藏最新 AI 修复层对比原画，松开恢复"));
    m_aiCompareBtn->setMinimumWidth(0);
    m_aiCompareBtn->setEnabled(false);
    m_aiCompareBtn->setCursor(Qt::PointingHandCursor);

    m_aiEraseResultBtn = new QPushButton(QStringLiteral("擦回原画"), page);
    m_aiEraseResultBtn->setObjectName(QStringLiteral("aiEraseResultButton"));
    m_aiEraseResultBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_aiEraseResultBtn->setToolTip(QStringLiteral("柔边擦除新建 AI 修复层局部，露出底层 100% 无损原画（支持 Ctrl+Z 撤销）"));
    m_aiEraseResultBtn->setCheckable(true);
    m_aiEraseResultBtn->setMinimumWidth(0);
    m_aiEraseResultBtn->setEnabled(false);
    m_aiEraseResultBtn->setCursor(Qt::PointingHandCursor);

    reviewRow->addWidget(m_aiCompareBtn, 1);
    reviewRow->addWidget(m_aiEraseResultBtn, 1);
    layout->addLayout(reviewRow);

    // 融合微调控制（边界色彩对齐 + 单向外羽化半径 + 不透明度）
    m_aiSeamlessColorCheck = new QCheckBox(QStringLiteral("边界色彩无缝对齐"), page);
    m_aiSeamlessColorCheck->setObjectName(QStringLiteral("aiSeamlessColorCheck"));
    m_aiSeamlessColorCheck->setToolTip(QStringLiteral("跨边界谐波融合消除 AI 修复区与周边原画的亮度与色温接缝"));
    m_aiSeamlessColorCheck->setChecked(true);
    layout->addWidget(m_aiSeamlessColorCheck);

    auto addBoundSlider = [&](const QString& titleText,
                              const QString& objName,
                              int minV,
                              int maxV,
                              int initV,
                              const QString& initText,
                              QSlider*& sliderOut,
                              QLabel*& valueOut) {
        auto* topRow = new QHBoxLayout();
        topRow->setContentsMargins(0, 0, 0, 0);
        auto* title = new QLabel(titleText, page);
        title->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
        valueOut = new QLabel(initText, page);
        valueOut->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
        topRow->addWidget(title);
        topRow->addStretch(1);
        topRow->addWidget(valueOut);
        layout->addLayout(topRow);

        sliderOut = new QSlider(Qt::Horizontal, page);
        sliderOut->setObjectName(objName);
        sliderOut->setRange(minV, maxV);
        sliderOut->setValue(initV);
        layout->addWidget(sliderOut);
    };

    addBoundSlider(QStringLiteral("边缘外羽化"), QStringLiteral("aiFeatherSlider"), 0, 32, 0, QStringLiteral("自动"), m_aiFeatherSlider, m_aiFeatherValueLabel);
    addBoundSlider(QStringLiteral("融合不透明度"), QStringLiteral("aiOpacitySlider"), 1, 100, 100, QStringLiteral("100%"), m_aiOpacitySlider, m_aiOpacityValueLabel);

    auto* hintLbl = new QLabel(
        QStringLiteral("框选：拖拽框选并可调边/平移；涂抹：多处分散涂抹自动分块，Alt+拖拽擦除；按住 \\ 对比原图，[ / ] 调笔刷。"),
        page);
    hintLbl->setWordWrap(true);
    hintLbl->setStyleSheet(QStringLiteral("color: #969696; font-size: 11px; background: transparent;"));
    layout->addWidget(hintLbl);

    connect(m_aiBoxModeBtn, &QPushButton::clicked, this, [this]() {
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setSelectionMode(AiRestoreSelectionMode::Box);
        }
        syncAiRestoreFieldsFromTool();
    });
    connect(m_aiPaintModeBtn, &QPushButton::clicked, this, [this]() {
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setSelectionMode(AiRestoreSelectionMode::Brush);
            m_aiRestoreTool->setEraseMode(false);
        }
        syncAiRestoreFieldsFromTool();
    });
    connect(m_aiEraseModeBtn, &QPushButton::clicked, this, [this]() {
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setSelectionMode(AiRestoreSelectionMode::Brush);
            m_aiRestoreTool->setEraseMode(true);
        }
        syncAiRestoreFieldsFromTool();
    });
    connect(m_aiBrushSizeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_aiBrushSizeValueLabel->setText(QStringLiteral("%1 px").arg(val));
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setDiameter(val);
        }
    });
    connect(m_aiLoadSelBtn, &QPushButton::clicked, this, [this]() {
        if (m_aiRestoreTool && m_document) {
            m_aiRestoreTool->loadMaskFromDocumentSelection(*m_document);
        }
    });
    connect(m_aiRestoreLastBtn, &QPushButton::clicked, this, [this]() {
        if (m_aiRestoreTool) {
            m_aiRestoreTool->restoreLastMask();
        }
    });
    connect(m_aiClearMaskBtn, &QPushButton::clicked, this, [this]() {
        if (m_aiRestoreTool) {
            m_aiRestoreTool->clearMask();
        }
    });
    connect(m_aiIntentCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingAi && m_aiRestoreTool && idx >= 0 && idx <= 3) {
            m_aiRestoreTool->setRestoreIntent(static_cast<ai::RestoreIntent>(idx));
        }
    });
    connect(m_aiAnalyzePromptBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiAnalyzePromptRequested);
    connect(m_aiPromptEdit, &QPlainTextEdit::textChanged, this, [this]() {
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setCustomPrompt(m_aiPromptEdit->toPlainText());
        }
    });
    connect(m_aiOutputModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setOutputToNewLayer(idx == 0);
        }
    });
    connect(m_aiSeamlessColorCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setSeamlessColorMatch(checked);
        }
    });
    connect(m_aiFeatherSlider, &QSlider::valueChanged, this, [this](int val) {
        m_aiFeatherValueLabel->setText(val == 0 ? QStringLiteral("自动") : QStringLiteral("%1 px").arg(val));
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setFeatherRadius(val);
        }
    });
    connect(m_aiOpacitySlider, &QSlider::valueChanged, this, [this](int val) {
        m_aiOpacityValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setOpacity(val);
        }
    });
    connect(m_aiRunBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiRestoreTriggered);
    connect(m_aiCancelBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiRestoreCancelRequested);
    connect(m_aiCompareBtn, &QPushButton::pressed, this, [this]() {
        if (m_aiRestoreTool) {
            m_aiRestoreTool->setComparingOriginal(true);
        } else {
            emit aiCompareOriginalChanged(true);
        }
    });
    connect(m_aiCompareBtn, &QPushButton::released, this, [this]() {
        if (m_aiRestoreTool) {
            m_aiRestoreTool->setComparingOriginal(false);
        } else {
            emit aiCompareOriginalChanged(false);
        }
    });
    connect(m_aiEraseResultBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (!m_syncingAi && m_aiRestoreTool) {
            m_aiRestoreTool->setSelectionMode(checked ? AiRestoreSelectionMode::EraseResult : AiRestoreSelectionMode::Box);
        }
        syncAiRestoreFieldsFromTool();
    });

    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createAiMattingPage()
{
    auto* page = new QWidget(m_pages);
    page->setObjectName(QStringLiteral("aiMattingPage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    layout->addWidget(createSectionTitle(QStringLiteral("智能抠图"), page));

    m_mattingModelStatusLabel = new QLabel(QStringLiteral("抠图引擎：检测中..."), page);
    m_mattingModelStatusLabel->setObjectName(QStringLiteral("aiMattingModelStatusLabel"));
    m_mattingModelStatusLabel->setWordWrap(true);
    m_mattingModelStatusLabel->setStyleSheet(QStringLiteral(
        "color: #BDBDBD; font-size: 11px; background-color: #262626; "
        "border: 1px solid #3C3C3C; border-radius: 3px; padding: 5px 7px;"));
    layout->addWidget(m_mattingModelStatusLabel);

    // 交互模式切换：点选/框选（默认） | 保留画笔 | 擦除画笔
    auto* modeRow = new QHBoxLayout();
    modeRow->setSpacing(4);
    m_mattingPromptModeBtn = new QPushButton(QStringLiteral("点选/框选"), page);
    m_mattingPromptModeBtn->setObjectName(QStringLiteral("aiMattingPromptModeButton"));
    m_mattingPromptModeBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mattingPromptModeBtn->setCheckable(true);
    m_mattingPromptModeBtn->setChecked(true);
    m_mattingPromptModeBtn->setCursor(Qt::PointingHandCursor);

    m_mattingKeepBrushBtn = new QPushButton(QStringLiteral("保留画笔"), page);
    m_mattingKeepBrushBtn->setObjectName(QStringLiteral("aiMattingKeepBrushButton"));
    m_mattingKeepBrushBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mattingKeepBrushBtn->setCheckable(true);
    m_mattingKeepBrushBtn->setEnabled(false);
    m_mattingKeepBrushBtn->setCursor(Qt::PointingHandCursor);

    m_mattingEraseBrushBtn = new QPushButton(QStringLiteral("擦除画笔"), page);
    m_mattingEraseBrushBtn->setObjectName(QStringLiteral("aiMattingEraseBrushButton"));
    m_mattingEraseBrushBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mattingEraseBrushBtn->setCheckable(true);
    m_mattingEraseBrushBtn->setEnabled(false);
    m_mattingEraseBrushBtn->setCursor(Qt::PointingHandCursor);

    modeRow->addWidget(m_mattingPromptModeBtn, 1);
    modeRow->addWidget(m_mattingKeepBrushBtn, 1);
    modeRow->addWidget(m_mattingEraseBrushBtn, 1);
    layout->addLayout(modeRow);

    // 手动微调画笔尺寸与清除涂抹（仅在保留/擦除画笔模式下显示）
    m_mattingBrushWidget = new QWidget(page);
    auto* brushLay = new QVBoxLayout(m_mattingBrushWidget);
    brushLay->setContentsMargins(0, 0, 0, 0);
    brushLay->setSpacing(4);
    auto* brushTop = new QHBoxLayout();
    brushTop->setContentsMargins(0, 0, 0, 0);
    auto* brushTitle = new QLabel(QStringLiteral("修补画笔大小"), m_mattingBrushWidget);
    brushTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_mattingBrushSizeValueLabel = new QLabel(QStringLiteral("36 px"), m_mattingBrushWidget);
    m_mattingBrushSizeValueLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
    brushTop->addWidget(brushTitle);
    brushTop->addStretch(1);
    brushTop->addWidget(m_mattingBrushSizeValueLabel);
    brushLay->addLayout(brushTop);

    m_mattingBrushSizeSlider = new QSlider(Qt::Horizontal, m_mattingBrushWidget);
    m_mattingBrushSizeSlider->setObjectName(QStringLiteral("aiMattingBrushSizeSlider"));
    m_mattingBrushSizeSlider->setRange(4, 300);
    m_mattingBrushSizeSlider->setValue(36);
    brushLay->addWidget(m_mattingBrushSizeSlider);

    m_mattingClearBrushBtn = new QPushButton(QStringLiteral("清除手动画笔修补"), m_mattingBrushWidget);
    m_mattingClearBrushBtn->setObjectName(QStringLiteral("aiMattingClearBrushButton"));
    m_mattingClearBrushBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mattingClearBrushBtn->setCursor(Qt::PointingHandCursor);
    m_mattingClearBrushBtn->setEnabled(false);
    brushLay->addWidget(m_mattingClearBrushBtn);
    m_mattingBrushWidget->setVisible(false);
    layout->addWidget(m_mattingBrushWidget);

    // 提示操作行：撤销一点 | 重置 | 按住对比
    auto* actRow = new QHBoxLayout();
    actRow->setSpacing(4);
    m_mattingUndoPromptBtn = new QPushButton(QStringLiteral("撤销一点"), page);
    m_mattingUndoPromptBtn->setObjectName(QStringLiteral("aiMattingUndoPromptButton"));
    m_mattingUndoPromptBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mattingUndoPromptBtn->setEnabled(false);
    m_mattingUndoPromptBtn->setCursor(Qt::PointingHandCursor);

    m_mattingResetBtn = new QPushButton(QStringLiteral("重置"), page);
    m_mattingResetBtn->setObjectName(QStringLiteral("aiMattingResetButton"));
    m_mattingResetBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mattingResetBtn->setEnabled(false);
    m_mattingResetBtn->setCursor(Qt::PointingHandCursor);

    m_mattingCompareBtn = new QPushButton(QStringLiteral("按住对比"), page);
    m_mattingCompareBtn->setObjectName(QStringLiteral("aiMattingCompareButton"));
    m_mattingCompareBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mattingCompareBtn->setToolTip(QStringLiteral("按住按钮（或在画布按住 \\ 键）瞬时查看原画，松开恢复抠图预览"));
    m_mattingCompareBtn->setEnabled(false);
    m_mattingCompareBtn->setCursor(Qt::PointingHandCursor);

    actRow->addWidget(m_mattingUndoPromptBtn, 1);
    actRow->addWidget(m_mattingResetBtn, 1);
    actRow->addWidget(m_mattingCompareBtn, 1);
    layout->addLayout(actRow);

    // 预览视图切换（红膜 / 透明棋盘 / 纯白底 / 纯黑底）
    auto* prevLbl = new QLabel(QStringLiteral("预览背景"), page);
    prevLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_mattingPreviewModeCombo = new QComboBox(page);
    m_mattingPreviewModeCombo->setObjectName(QStringLiteral("aiMattingPreviewModeCombo"));
    m_mattingPreviewModeCombo->addItems({
        QStringLiteral("红膜叠加 (定位原画)"),
        QStringLiteral("透明棋盘格 (查透明边缘)"),
        QStringLiteral("纯白底 (查暗边杂色)"),
        QStringLiteral("纯黑底 (查泛黄/白边)"),
    });
    layout->addWidget(prevLbl);
    layout->addWidget(m_mattingPreviewModeCombo);

    // 候选粒度层级
    auto* varLbl = new QLabel(QStringLiteral("分割粒度"), page);
    varLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_mattingVariantCombo = new QComboBox(page);
    m_mattingVariantCombo->setObjectName(QStringLiteral("aiMattingVariantCombo"));
    m_mattingVariantCombo->addItems({
        QStringLiteral("自动最佳 (推荐)"),
        QStringLiteral("标准单目标 (头 0)"),
        QStringLiteral("精细局部 (层 1)"),
        QStringLiteral("中景主体 (层 2)"),
        QStringLiteral("宽域整体 (层 3)"),
    });
    layout->addWidget(varLbl);
    layout->addWidget(m_mattingVariantCombo);

    // 边缘精修滑块（引导滤波强度、轮廓缩扩、羽化）
    auto addMattingSlider = [&](const QString& titleText,
                                const QString& objName,
                                int minV,
                                int maxV,
                                int initV,
                                const QString& initText,
                                QSlider*& sliderOut,
                                QLabel*& valueOut) {
        auto* topRow = new QHBoxLayout();
        topRow->setContentsMargins(0, 0, 0, 0);
        auto* title = new QLabel(titleText, page);
        title->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
        valueOut = new QLabel(initText, page);
        valueOut->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
        topRow->addWidget(title);
        topRow->addStretch(1);
        topRow->addWidget(valueOut);
        layout->addLayout(topRow);

        sliderOut = new QSlider(Qt::Horizontal, page);
        sliderOut->setObjectName(objName);
        sliderOut->setRange(minV, maxV);
        sliderOut->setValue(initV);
        layout->addWidget(sliderOut);
    };

    addMattingSlider(QStringLiteral("边缘贴合 (RGB引导)"), QStringLiteral("aiMattingEdgeRefineSlider"), 0, 100, 65, QStringLiteral("65%"), m_mattingEdgeRefineSlider, m_mattingEdgeRefineValueLabel);
    addMattingSlider(QStringLiteral("轮廓缩扩"), QStringLiteral("aiMattingExpandSlider"), -10, 10, 0, QStringLiteral("0 px"), m_mattingExpandSlider, m_mattingExpandValueLabel);
    addMattingSlider(QStringLiteral("边缘羽化"), QStringLiteral("aiMattingFeatherSlider"), 0, 20, 1, QStringLiteral("1 px"), m_mattingFeatherSlider, m_mattingFeatherValueLabel);

    m_mattingDecontaminateCheck = new QCheckBox(QStringLiteral("边缘去色溢 (净化泛黄底边)"), page);
    m_mattingDecontaminateCheck->setObjectName(QStringLiteral("aiMattingDecontaminateCheck"));
    m_mattingDecontaminateCheck->setToolTip(QStringLiteral("对半透明边缘像素进行前景色净化，消除抠出物四周残留的绢本/宣纸黄边"));
    m_mattingDecontaminateCheck->setChecked(true);
    layout->addWidget(m_mattingDecontaminateCheck);

    // 输出方式
    auto* outLbl = new QLabel(QStringLiteral("输出方式"), page);
    outLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_mattingOutputModeCombo = new QComboBox(page);
    m_mattingOutputModeCombo->setObjectName(QStringLiteral("aiMattingOutputModeCombo"));
    m_mattingOutputModeCombo->addItems({
        QStringLiteral("抠出到新建图层 (非破坏性)"),
        QStringLiteral("转为文档选区 (蚂蚁线)"),
        QStringLiteral("剪切到新建图层"),
        QStringLiteral("删除当前图层背景"),
    });
    layout->addWidget(outLbl);
    layout->addWidget(m_mattingOutputModeCombo);

    m_mattingApplyBtn = new QPushButton(QStringLiteral("应用抠图结果 (Enter)"), page);
    m_mattingApplyBtn->setObjectName(QStringLiteral("aiMattingApplyButton"));
    m_mattingApplyBtn->setProperty("role", QStringLiteral("inspectorAction"));
    m_mattingApplyBtn->setEnabled(false);
    m_mattingApplyBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_mattingApplyBtn);

    m_mattingCancelBtn = new QPushButton(QStringLiteral("取消计算 (Esc)"), page);
    m_mattingCancelBtn->setObjectName(QStringLiteral("aiMattingCancelButton"));
    m_mattingCancelBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mattingCancelBtn->setCursor(Qt::PointingHandCursor);
    m_mattingCancelBtn->setVisible(false);
    layout->addWidget(m_mattingCancelBtn);

    m_mattingProgressBar = new QProgressBar(page);
    m_mattingProgressBar->setObjectName(QStringLiteral("aiMattingProgressBar"));
    m_mattingProgressBar->setRange(0, 100);
    m_mattingProgressBar->setValue(0);
    m_mattingProgressBar->setTextVisible(false);
    m_mattingProgressBar->setFixedHeight(6);
    m_mattingProgressBar->setStyleSheet(QStringLiteral(
        "QProgressBar { background: #222222; border: 1px solid #3C3C3C; border-radius: 3px; }"
        "QProgressBar::chunk { background: #4A90D9; border-radius: 2px; }"));
    m_mattingProgressBar->setVisible(false);
    layout->addWidget(m_mattingProgressBar);

    m_mattingStatusLabel = new QLabel(page);
    m_mattingStatusLabel->setObjectName(QStringLiteral("aiMattingStatusLabel"));
    m_mattingStatusLabel->setWordWrap(true);
    m_mattingStatusLabel->setVisible(false);
    layout->addWidget(m_mattingStatusLabel);

    auto* hintLbl = new QLabel(
        QStringLiteral("拖拽拉框选中目标，左键点击添加保留点 (+)，右键或 Alt+点击添加排除点 (−)；按住 \\ 对比原图，Backspace 撤销上一点，[ / ] 调画笔。"),
        page);
    hintLbl->setWordWrap(true);
    hintLbl->setStyleSheet(QStringLiteral("color: #969696; font-size: 11px; background: transparent;"));
    layout->addWidget(hintLbl);

    connect(m_mattingPromptModeBtn, &QPushButton::clicked, this, [this]() {
        if (!m_syncingMatting && m_aiMattingTool) {
            m_aiMattingTool->setInteractionMode(AiMattingInteractionMode::Prompt);
        }
        syncAiMattingFieldsFromTool();
    });
    connect(m_mattingKeepBrushBtn, &QPushButton::clicked, this, [this]() {
        if (!m_syncingMatting && m_aiMattingTool) {
            m_aiMattingTool->setInteractionMode(AiMattingInteractionMode::KeepBrush);
        }
        syncAiMattingFieldsFromTool();
    });
    connect(m_mattingEraseBrushBtn, &QPushButton::clicked, this, [this]() {
        if (!m_syncingMatting && m_aiMattingTool) {
            m_aiMattingTool->setInteractionMode(AiMattingInteractionMode::EraseBrush);
        }
        syncAiMattingFieldsFromTool();
    });
    connect(m_mattingBrushSizeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_mattingBrushSizeValueLabel->setText(QStringLiteral("%1 px").arg(val));
        if (!m_syncingMatting && m_aiMattingTool) {
            m_aiMattingTool->setBrushDiameter(val);
        }
    });
    connect(m_mattingClearBrushBtn, &QPushButton::clicked, this, [this]() {
        if (m_aiMattingTool) {
            m_aiMattingTool->clearManualBrushEdits();
        }
    });
    connect(m_mattingUndoPromptBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiMattingUndoPromptRequested);
    connect(m_mattingResetBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiMattingResetRequested);
    connect(m_mattingCompareBtn, &QPushButton::pressed, this, [this]() {
        if (m_aiMattingTool) {
            m_aiMattingTool->setComparingOriginal(true);
        }
        emit aiMattingCompareOriginalChanged(true);
    });
    connect(m_mattingCompareBtn, &QPushButton::released, this, [this]() {
        if (m_aiMattingTool) {
            m_aiMattingTool->setComparingOriginal(false);
        }
        emit aiMattingCompareOriginalChanged(false);
    });
    connect(m_mattingPreviewModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingMatting && m_aiMattingTool && idx >= 0 && idx <= 3) {
            m_aiMattingTool->setPreviewMode(static_cast<algo::MattingPreviewMode>(idx));
        }
    });
    connect(m_mattingVariantCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingMatting && m_aiMattingTool && idx >= 0 && idx <= 4) {
            m_aiMattingTool->setMaskVariant(idx - 1); // 0 -> -1(auto), 1..4 -> 0..3
        }
    });
    connect(m_mattingEdgeRefineSlider, &QSlider::valueChanged, this, [this](int val) {
        m_mattingEdgeRefineValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingMatting && m_aiMattingTool) {
            m_aiMattingTool->setEdgeRefineStrength(val);
        }
    });
    connect(m_mattingExpandSlider, &QSlider::valueChanged, this, [this](int val) {
        m_mattingExpandValueLabel->setText(val > 0 ? QStringLiteral("+%1 px").arg(val) : QStringLiteral("%1 px").arg(val));
        if (!m_syncingMatting && m_aiMattingTool) {
            m_aiMattingTool->setExpandShrinkPx(val);
        }
    });
    connect(m_mattingFeatherSlider, &QSlider::valueChanged, this, [this](int val) {
        m_mattingFeatherValueLabel->setText(QStringLiteral("%1 px").arg(val));
        if (!m_syncingMatting && m_aiMattingTool) {
            m_aiMattingTool->setFeatherRadiusPx(val);
        }
    });
    connect(m_mattingDecontaminateCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingMatting && m_aiMattingTool) {
            m_aiMattingTool->setDecontaminateEdges(checked);
        }
    });
    connect(m_mattingOutputModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingMatting && m_aiMattingTool && idx >= 0 && idx <= 3) {
            m_aiMattingTool->setOutputMode(static_cast<algo::MattingOutputMode>(idx));
        }
    });
    connect(m_mattingApplyBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiMattingApplyRequested);
    connect(m_mattingCancelBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiMattingCancelRequested);

    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createHdRestorePage()
{
    auto* page = new QWidget(m_pages);
    page->setObjectName(QStringLiteral("hdRestorePage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    layout->addWidget(createSectionTitle(QStringLiteral("高清修复"), page));

    // 模型与配置摘要卡片
    auto* cfgCard = new QWidget(page);
    cfgCard->setStyleSheet(QStringLiteral(
        "QWidget { background-color: #262626; border: 1px solid #3C3C3C; border-radius: 3px; }"));
    auto* cfgLay = new QHBoxLayout(cfgCard);
    cfgLay->setContentsMargins(7, 6, 7, 6);
    cfgLay->setSpacing(6);

    m_hdModelStatusLabel = new QLabel(QStringLiteral("提示词 VL：doubao-seed-2-1-pro-260915<br/>修复模型：doubao-seedream-5-5-261028"), cfgCard);
    m_hdModelStatusLabel->setObjectName(QStringLiteral("hdModelStatusLabel"));
    m_hdModelStatusLabel->setWordWrap(true);
    m_hdModelStatusLabel->setStyleSheet(QStringLiteral("color: #BDBDBD; font-size: 11px; border: none; background: transparent;"));

    auto* cfgBtn = new QPushButton(QStringLiteral("配置"), cfgCard);
    cfgBtn->setObjectName(QStringLiteral("hdSettingsButton"));
    cfgBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    cfgBtn->setFixedWidth(44);
    cfgBtn->setCursor(Qt::PointingHandCursor);
    connect(cfgBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::aiSettingsRequested);

    cfgLay->addWidget(m_hdModelStatusLabel, 1);
    cfgLay->addWidget(cfgBtn, 0, Qt::AlignTop);
    layout->addWidget(cfgCard);

    // 1. 修复模式
    auto* modeLbl = new QLabel(QStringLiteral("修复模式"), page);
    modeLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_hdModeCombo = new QComboBox(page);
    m_hdModeCombo->setObjectName(QStringLiteral("hdModeCombo"));
    m_hdModeCombo->addItems({
        QStringLiteral("保真提清 (推荐·变清晰)"),
        QStringLiteral("高清去瑕 (提清+清污除折)"),
        QStringLiteral("深度重构 (重度模糊翻新)"),
    });
    layout->addWidget(modeLbl);
    layout->addWidget(m_hdModeCombo);

    // 2. 处理范围（整幅画面 / 仅当前视口）
    auto* scopeLbl = new QLabel(QStringLiteral("修复范围"), page);
    scopeLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_hdScopeCombo = new QComboBox(page);
    m_hdScopeCombo->setObjectName(QStringLiteral("hdScopeCombo"));
    m_hdScopeCombo->addItems({
        QStringLiteral("整幅画面 (单次高清重建)"),
        QStringLiteral("仅当前视口 (超大图局部1:1精修)"),
    });
    layout->addWidget(scopeLbl);
    layout->addWidget(m_hdScopeCombo);

    // 3. 目标分辨率规格（原尺寸 / 2K / 3K）
    auto* resLbl = new QLabel(QStringLiteral("清晰度规格"), page);
    resLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_hdResolutionCombo = new QComboBox(page);
    m_hdResolutionCombo->setObjectName(QStringLiteral("hdResolutionCombo"));
    m_hdResolutionCombo->addItems({
        QStringLiteral("原尺寸精修"),
        QStringLiteral("2K 高清 (~400万像素)"),
        QStringLiteral("3K 超清 (~830万像素)"),
    });
    m_hdResolutionCombo->setCurrentIndex(0);
    layout->addWidget(resLbl);
    layout->addWidget(m_hdResolutionCombo);

    m_hdUpscaleCanvasCheck = new QCheckBox(QStringLiteral("低清图同步超分放大画布"), page);
    m_hdUpscaleCanvasCheck->setObjectName(QStringLiteral("hdUpscaleCanvasCheck"));
    m_hdUpscaleCanvasCheck->setToolTip(QStringLiteral("当原图分辨率低于所选 2K/3K 规格时，自动同步提升画布为真超清分辨率（支持 Ctrl+Z 退回原尺寸）"));
    m_hdUpscaleCanvasCheck->setChecked(true);
    layout->addWidget(m_hdUpscaleCanvasCheck);

    // 4. VL 诊断提示词预览与微调
    auto* promptHeader = new QHBoxLayout();
    promptHeader->setContentsMargins(0, 0, 0, 0);
    promptHeader->setSpacing(4);
    m_hdUseVlCheck = new QCheckBox(QStringLiteral("VL 智能诊断"), page);
    m_hdUseVlCheck->setObjectName(QStringLiteral("hdUseVlCheck"));
    m_hdUseVlCheck->setToolTip(QStringLiteral("先用豆包 Seed VL 诊断模糊噪点并定位题跋/印章/五官保护区，防乱码改字"));
    m_hdUseVlCheck->setChecked(true);

    m_hdAnalyzePromptBtn = new QPushButton(QStringLiteral("生成诊断指令"), page);
    m_hdAnalyzePromptBtn->setObjectName(QStringLiteral("hdAnalyzePromptButton"));
    m_hdAnalyzePromptBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_hdAnalyzePromptBtn->setCursor(Qt::PointingHandCursor);
    m_hdAnalyzePromptBtn->setStyleSheet(QStringLiteral("padding: 2px 6px; font-size: 11px;"));
    promptHeader->addWidget(m_hdUseVlCheck);
    promptHeader->addStretch(1);
    promptHeader->addWidget(m_hdAnalyzePromptBtn);
    layout->addLayout(promptHeader);

    m_hdPromptEdit = new QPlainTextEdit(page);
    m_hdPromptEdit->setObjectName(QStringLiteral("hdPromptEdit"));
    m_hdPromptEdit->setPlaceholderText(QStringLiteral("留空将自动诊断或按预设执行；也可先生成预览后微调"));
    m_hdPromptEdit->setFixedHeight(58);
    m_hdPromptEdit->setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background-color: #222222; color: #E6E6E6; border: 1px solid #4A4A4A; "
        "border-radius: 3px; padding: 4px 6px; font-size: 11px; }"
        "QPlainTextEdit:focus { border: 1px solid #5294E2; }"));
    layout->addWidget(m_hdPromptEdit);

    // 5. 主执行区 + 进度条 + 状态反馈
    m_hdRunBtn = new QPushButton(QStringLiteral("执行高清修复 (Enter)"), page);
    m_hdRunBtn->setObjectName(QStringLiteral("hdRunRestoreButton"));
    m_hdRunBtn->setProperty("role", QStringLiteral("inspectorAction"));
    m_hdRunBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_hdRunBtn);

    m_hdCancelBtn = new QPushButton(QStringLiteral("取消当前任务 (Esc)"), page);
    m_hdCancelBtn->setObjectName(QStringLiteral("hdCancelRestoreButton"));
    m_hdCancelBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_hdCancelBtn->setCursor(Qt::PointingHandCursor);
    m_hdCancelBtn->setVisible(false);
    layout->addWidget(m_hdCancelBtn);

    m_hdProgressBar = new QProgressBar(page);
    m_hdProgressBar->setObjectName(QStringLiteral("hdProgressBar"));
    m_hdProgressBar->setRange(0, 100);
    m_hdProgressBar->setValue(0);
    m_hdProgressBar->setTextVisible(false);
    m_hdProgressBar->setFixedHeight(6);
    m_hdProgressBar->setStyleSheet(QStringLiteral(
        "QProgressBar { background: #222222; border: 1px solid #3C3C3C; border-radius: 3px; }"
        "QProgressBar::chunk { background: #4A90D9; border-radius: 2px; }"));
    m_hdProgressBar->setVisible(false);
    layout->addWidget(m_hdProgressBar);

    m_hdStatusLabel = new QLabel(page);
    m_hdStatusLabel->setObjectName(QStringLiteral("hdStatusLabel"));
    m_hdStatusLabel->setWordWrap(true);
    m_hdStatusLabel->setVisible(false);
    layout->addWidget(m_hdStatusLabel);

    // 6. 审阅闭环区：卷帘对比 | 按住对比 | 擦回原画
    auto* reviewRow = new QHBoxLayout();
    reviewRow->setSpacing(4);
    m_hdCurtainBtn = new QPushButton(QStringLiteral("卷帘对比"), page);
    m_hdCurtainBtn->setObjectName(QStringLiteral("hdCurtainButton"));
    m_hdCurtainBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_hdCurtainBtn->setToolTip(QStringLiteral("在画布上显示可左右拖拽的分屏卷帘，实时对比修复前与高清修复后效果"));
    m_hdCurtainBtn->setCheckable(true);
    m_hdCurtainBtn->setEnabled(false);
    m_hdCurtainBtn->setCursor(Qt::PointingHandCursor);

    m_hdCompareBtn = new QPushButton(QStringLiteral("按住对比"), page);
    m_hdCompareBtn->setObjectName(QStringLiteral("hdCompareOriginalButton"));
    m_hdCompareBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_hdCompareBtn->setToolTip(QStringLiteral("按住按钮（或在画布按住 \\ 键）瞬时隐藏高清层对比原画"));
    m_hdCompareBtn->setEnabled(false);
    m_hdCompareBtn->setCursor(Qt::PointingHandCursor);

    m_hdEraseResultBtn = new QPushButton(QStringLiteral("擦回原画"), page);
    m_hdEraseResultBtn->setObjectName(QStringLiteral("hdEraseResultButton"));
    m_hdEraseResultBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_hdEraseResultBtn->setToolTip(QStringLiteral("柔边擦除高清修复层局部（如极小题跋字），露出底层无损原画"));
    m_hdEraseResultBtn->setCheckable(true);
    m_hdEraseResultBtn->setEnabled(false);
    m_hdEraseResultBtn->setCursor(Qt::PointingHandCursor);

    reviewRow->addWidget(m_hdCurtainBtn, 1);
    reviewRow->addWidget(m_hdCompareBtn, 1);
    reviewRow->addWidget(m_hdEraseResultBtn, 1);
    layout->addLayout(reviewRow);

    // 擦回原画笔刷大小（仅在擦回模式下展开）
    m_hdBrushWidget = new QWidget(page);
    auto* brushLay = new QVBoxLayout(m_hdBrushWidget);
    brushLay->setContentsMargins(0, 0, 0, 0);
    brushLay->setSpacing(3);
    auto* bTop = new QHBoxLayout();
    bTop->setContentsMargins(0, 0, 0, 0);
    auto* bTitle = new QLabel(QStringLiteral("擦回画笔大小"), m_hdBrushWidget);
    bTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_hdBrushSizeValueLabel = new QLabel(QStringLiteral("48 px"), m_hdBrushWidget);
    m_hdBrushSizeValueLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
    bTop->addWidget(bTitle);
    bTop->addStretch(1);
    bTop->addWidget(m_hdBrushSizeValueLabel);
    brushLay->addLayout(bTop);

    m_hdBrushSizeSlider = new QSlider(Qt::Horizontal, m_hdBrushWidget);
    m_hdBrushSizeSlider->setObjectName(QStringLiteral("hdBrushSizeSlider"));
    m_hdBrushSizeSlider->setRange(6, 300);
    m_hdBrushSizeSlider->setValue(48);
    brushLay->addWidget(m_hdBrushSizeSlider);
    m_hdBrushWidget->setVisible(false);
    layout->addWidget(m_hdBrushWidget);

    // 7. 色调保护与融合强度
    m_hdPreserveToneCheck = new QCheckBox(QStringLiteral("保持原画色调 (防偏色)"), page);
    m_hdPreserveToneCheck->setObjectName(QStringLiteral("hdPreserveToneCheck"));
    m_hdPreserveToneCheck->setToolTip(QStringLiteral("100% 保留高清细节纹理，同时将整体低频色温与明度锚定回原画包浆基准"));
    m_hdPreserveToneCheck->setChecked(true);
    layout->addWidget(m_hdPreserveToneCheck);

    auto* strTop = new QHBoxLayout();
    strTop->setContentsMargins(0, 0, 0, 0);
    auto* strTitle = new QLabel(QStringLiteral("修复强度 (图层不透明度)"), page);
    strTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_hdStrengthValueLabel = new QLabel(QStringLiteral("100%"), page);
    m_hdStrengthValueLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
    strTop->addWidget(strTitle);
    strTop->addStretch(1);
    strTop->addWidget(m_hdStrengthValueLabel);
    layout->addLayout(strTop);

    m_hdStrengthSlider = new QSlider(Qt::Horizontal, page);
    m_hdStrengthSlider->setObjectName(QStringLiteral("hdStrengthSlider"));
    m_hdStrengthSlider->setRange(0, 100);
    m_hdStrengthSlider->setValue(100);
    layout->addWidget(m_hdStrengthSlider);

    auto* hintLbl = new QLabel(
        QStringLiteral("完成后自动开启画布「卷帘对比」，放大拖动分割线可逐像素检查清晰度；按住 \\ 键对比原图，个别小字可用「擦回原画」柔边退回。"),
        page);
    hintLbl->setWordWrap(true);
    hintLbl->setStyleSheet(QStringLiteral("color: #969696; font-size: 11px; background: transparent;"));
    layout->addWidget(hintLbl);

    connect(m_hdModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingHd && m_hdRestoreTool && idx >= 0 && idx <= 2) {
            m_hdRestoreTool->setHdMode(static_cast<ai::HdRestoreMode>(idx));
        }
    });
    connect(m_hdScopeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingHd && m_hdRestoreTool && idx >= 0 && idx <= 1) {
            m_hdRestoreTool->setScope(static_cast<ai::HdRestoreScope>(idx));
        }
        syncHdRestoreFieldsFromTool();
    });
    connect(m_hdResolutionCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (!m_syncingHd && m_hdRestoreTool && idx >= 0 && idx <= 2) {
            m_hdRestoreTool->setResolutionPreset(static_cast<ai::HdRestoreResolutionPreset>(idx));
        }
        syncHdRestoreFieldsFromTool();
    });
    connect(m_hdUpscaleCanvasCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingHd && m_hdRestoreTool) {
            m_hdRestoreTool->setUpscaleCanvasWhenHigher(checked);
        }
    });
    connect(m_hdUseVlCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingHd && m_hdRestoreTool) {
            m_hdRestoreTool->setUseVlAnalyze(checked);
        }
    });
    connect(m_hdAnalyzePromptBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::hdAnalyzePromptRequested);
    connect(m_hdPromptEdit, &QPlainTextEdit::textChanged, this, [this]() {
        if (!m_syncingHd && m_hdRestoreTool) {
            m_hdRestoreTool->setCustomPrompt(m_hdPromptEdit->toPlainText());
        }
    });
    connect(m_hdPreserveToneCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingHd && m_hdRestoreTool) {
            m_hdRestoreTool->setPreserveTone(checked);
        }
    });
    connect(m_hdStrengthSlider, &QSlider::valueChanged, this, [this](int val) {
        m_hdStrengthValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (!m_syncingHd && m_hdRestoreTool) {
            m_hdRestoreTool->setStrength(val);
            emit hdStrengthChanged(val, !m_hdStrengthSlider->isSliderDown());
        }
    });
    connect(m_hdStrengthSlider, &QSlider::sliderReleased, this, [this]() {
        if (!m_syncingHd && m_hdRestoreTool) {
            emit hdStrengthChanged(m_hdStrengthSlider->value(), true);
        }
    });
    connect(m_hdRunBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::hdRestoreTriggered);
    connect(m_hdCancelBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::hdRestoreCancelRequested);
    connect(m_hdCurtainBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (!m_syncingHd && m_hdRestoreTool) {
            if (checked) {
                m_hdRestoreTool->setInteractionMode(HdRestoreInteractionMode::Review);
            }
            m_hdRestoreTool->setCurtainEnabled(checked);
        }
        syncHdRestoreFieldsFromTool();
    });
    connect(m_hdCompareBtn, &QPushButton::pressed, this, [this]() {
        if (m_hdRestoreTool) {
            m_hdRestoreTool->setComparingOriginal(true);
        }
        emit hdCompareOriginalChanged(true);
    });
    connect(m_hdCompareBtn, &QPushButton::released, this, [this]() {
        if (m_hdRestoreTool) {
            m_hdRestoreTool->setComparingOriginal(false);
        }
        emit hdCompareOriginalChanged(false);
    });
    connect(m_hdEraseResultBtn, &QPushButton::clicked, this, [this](bool checked) {
        if (!m_syncingHd && m_hdRestoreTool) {
            if (checked) {
                m_hdRestoreTool->setCurtainEnabled(false);
                m_hdRestoreTool->setInteractionMode(HdRestoreInteractionMode::EraseResult);
            } else {
                m_hdRestoreTool->setInteractionMode(HdRestoreInteractionMode::Review);
            }
        }
        syncHdRestoreFieldsFromTool();
    });
    connect(m_hdBrushSizeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_hdBrushSizeValueLabel->setText(QStringLiteral("%1 px").arg(val));
        if (!m_syncingHd && m_hdRestoreTool) {
            m_hdRestoreTool->setEraseBrushDiameter(val);
        }
    });

    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createAutoColorPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    layout->addWidget(createSectionTitle(QStringLiteral("自动校色 (24色卡)"), page));

    auto* stdLabel = new QLabel(QStringLiteral("色卡标准"), page);
    stdLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_autoStandardCombo = new QComboBox(page);
    m_autoStandardCombo->setObjectName(QStringLiteral("autoColorStandardCombo"));
    m_autoStandardCombo->addItems({
        algo::colorCardStandardName(algo::ColorCardStandard::CalibriteClassicNew),
        algo::colorCardStandardName(algo::ColorCardStandard::ColorCheckerClassicLegacy),
    });
    layout->addWidget(stdLabel);
    layout->addWidget(m_autoStandardCombo);

    m_autoRefImgBtn = new QPushButton(QStringLiteral("从参考色卡图校色…"), page);
    m_autoRefImgBtn->setObjectName(QStringLiteral("autoColorRefImageButton"));
    m_autoRefImgBtn->setProperty("role", QStringLiteral("inspectorAction"));
    m_autoRefImgBtn->setToolTip(QStringLiteral("打开同光源下拍摄的 24 色卡参考图，在弹窗中定位色卡并执行自动校色"));
    m_autoRefImgBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_autoRefImgBtn);

    m_autoStatusLabel = new QLabel(page);
    m_autoStatusLabel->setObjectName(QStringLiteral("autoColorStatusLabel"));
    m_autoStatusLabel->setWordWrap(true);
    setAutoColorStatus(QString(), false);
    layout->addWidget(m_autoStatusLabel);

    // 24 色卡对照色块网格
    auto* gridHeader = new QHBoxLayout();
    gridHeader->setContentsMargins(0, 2, 0, 0);
    auto* gridTitle = new QLabel(QStringLiteral("24 色卡对照"), page);
    gridTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    auto* gridHint = new QLabel(QStringLiteral("左标准 / 右校色"), page);
    gridHint->setStyleSheet(QStringLiteral("color: #8E8E8E; font-size: 10px; background: transparent;"));
    gridHeader->addWidget(gridTitle);
    gridHeader->addStretch(1);
    gridHeader->addWidget(gridHint);
    layout->addLayout(gridHeader);

    m_autoSwatchGrid = new ColorCardSwatchGridWidget(page);
    layout->addWidget(m_autoSwatchGrid);

    // 选中单色块实时精细微调卡片（专为 214px 暗色窄栏设计，单列全宽滑块零溢出）
    m_autoPatchDetailBox = new QWidget(page);
    m_autoPatchDetailBox->setObjectName(QStringLiteral("autoColorPatchDetailBox"));
    m_autoPatchDetailBox->setMinimumWidth(0);
    m_autoPatchDetailBox->setVisible(false);
    auto* detailLayout = new QVBoxLayout(m_autoPatchDetailBox);
    detailLayout->setContentsMargins(7, 7, 7, 7);
    detailLayout->setSpacing(6);

    auto* patchTopRow = new QHBoxLayout();
    patchTopRow->setContentsMargins(0, 0, 0, 0);
    patchTopRow->setSpacing(4);
    m_autoPatchTitleLabel = new QLabel(QStringLiteral("#1 A1 深肤色"), m_autoPatchDetailBox);
    m_autoPatchTitleLabel->setStyleSheet(QStringLiteral("color: #E2E2E2; font-size: 11px; font-weight: 600; background: transparent;"));
    m_autoPatchDeltaELabel = new QLabel(QStringLiteral("ΔE 0.00"), m_autoPatchDetailBox);
    m_autoPatchDeltaELabel->setStyleSheet(QStringLiteral("color: #8FD694; font-size: 11px; background: transparent;"));
    patchTopRow->addWidget(m_autoPatchTitleLabel);
    patchTopRow->addStretch(1);
    patchTopRow->addWidget(m_autoPatchDeltaELabel);
    detailLayout->addLayout(patchTopRow);

    // 标准参考色 vs 校色后结果双色块对比
    auto* swatchCompareRow = new QHBoxLayout();
    swatchCompareRow->setContentsMargins(0, 0, 0, 0);
    swatchCompareRow->setSpacing(6);

    auto makeSwatchColumn = [&](const QString& caption, QLabel*& swatchOut, QLabel*& hexOut) {
        auto* col = new QVBoxLayout();
        col->setContentsMargins(0, 0, 0, 0);
        col->setSpacing(2);
        auto* cap = new QLabel(caption, m_autoPatchDetailBox);
        cap->setStyleSheet(QStringLiteral("color: #A0A0A0; font-size: 10px; background: transparent;"));
        swatchOut = new QLabel(m_autoPatchDetailBox);
        swatchOut->setFixedHeight(20);
        swatchOut->setMinimumWidth(0);
        swatchOut->setStyleSheet(QStringLiteral("background-color: #333333; border: 1px solid #4A4A4A; border-radius: 3px;"));
        hexOut = new QLabel(QStringLiteral("#000000"), m_autoPatchDetailBox);
        hexOut->setStyleSheet(QStringLiteral("color: #B4B4B4; font-size: 10px; background: transparent;"));
        col->addWidget(cap);
        col->addWidget(swatchOut);
        col->addWidget(hexOut);
        return col;
    };

    swatchCompareRow->addLayout(makeSwatchColumn(QStringLiteral("标准参考色"), m_autoPatchRefSwatch, m_autoPatchRefHex), 1);
    swatchCompareRow->addLayout(makeSwatchColumn(QStringLiteral("校色后结果"), m_autoPatchCorSwatch, m_autoPatchCorHex), 1);
    detailLayout->addLayout(swatchCompareRow);

    // 通道模式切换：RGB / HSB / CMYK
    auto* spaceRow = new QHBoxLayout();
    spaceRow->setContentsMargins(0, 0, 0, 0);
    spaceRow->setSpacing(4);
    const char* spaceLabels[3] = {"RGB", "HSB", "CMYK"};
    const char* spaceNames[3] = {"autoColorPatchRgbBtn", "autoColorPatchHsbBtn", "autoColorPatchCmykBtn"};
    for (int i = 0; i < 3; ++i) {
        auto* btn = new QPushButton(QString::fromLatin1(spaceLabels[i]), m_autoPatchDetailBox);
        btn->setObjectName(QString::fromLatin1(spaceNames[i]));
        btn->setProperty("role", QStringLiteral("inspectorSecondary"));
        btn->setCheckable(true);
        btn->setChecked(i == 0);
        btn->setCursor(Qt::PointingHandCursor);
        m_autoPatchSpaceBtns[i] = btn;
        spaceRow->addWidget(btn, 1);
        connect(btn, &QPushButton::clicked, this, [this, i]() {
            m_autoPatchColorSpace = i;
            for (int k = 0; k < 3; ++k) {
                if (m_autoPatchSpaceBtns[k]) {
                    m_autoPatchSpaceBtns[k]->setChecked(k == i);
                }
            }
            refreshAutoColorPatchEditor();
        });
    }
    detailLayout->addLayout(spaceRow);

    // 4 行可复用单列通道微调滑块（RGB/HSB 用前 3 行，CMYK 用全部 4 行）
    for (int row = 0; row < 4; ++row) {
        auto* rw = new QWidget(m_autoPatchDetailBox);
        rw->setMinimumWidth(0);
        auto* rv = new QVBoxLayout(rw);
        rv->setContentsMargins(0, 0, 0, 0);
        rv->setSpacing(2);

        auto* top = new QHBoxLayout();
        top->setContentsMargins(0, 0, 0, 0);
        auto* chLbl = new QLabel(rw);
        chLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 11px; background: transparent;"));
        auto* valLbl = new QLabel(rw);
        valLbl->setStyleSheet(QStringLiteral("color: #A8A8A8; font-size: 11px; background: transparent;"));
        top->addWidget(chLbl);
        top->addStretch(1);
        top->addWidget(valLbl);

        auto* slider = new QSlider(Qt::Horizontal, rw);
        slider->setObjectName(QStringLiteral("autoColorPatchSlider_%1").arg(row));
        slider->setRange(0, 255);

        rv->addLayout(top);
        rv->addWidget(slider);
        detailLayout->addWidget(rw);

        m_autoPatchRowWidgets[row] = rw;
        m_autoPatchRowLabels[row] = chLbl;
        m_autoPatchRowValues[row] = valLbl;
        m_autoPatchRowSliders[row] = slider;

        connect(slider, &QSlider::valueChanged, this, [this](int) {
            if (!m_syncingAutoColor) {
                emitAutoColorPatchSliderEdit(false);
            }
        });
        connect(slider, &QSlider::sliderReleased, this, [this]() {
            if (!m_syncingAutoColor) {
                emitAutoColorPatchSliderEdit(true);
            }
        });
    }

    m_autoPatchResetBtn = new QPushButton(QStringLiteral("重置当前色块微调"), m_autoPatchDetailBox);
    m_autoPatchResetBtn->setObjectName(QStringLiteral("autoColorResetPatchButton"));
    m_autoPatchResetBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_autoPatchResetBtn->setCursor(Qt::PointingHandCursor);
    detailLayout->addWidget(m_autoPatchResetBtn);
    layout->addWidget(m_autoPatchDetailBox);

    // 实时预览开关
    m_autoPreviewCheck = new QCheckBox(QStringLiteral("预览校色"), page);
    m_autoPreviewCheck->setObjectName(QStringLiteral("autoColorPreviewCheck"));
    m_autoPreviewCheck->setChecked(true);
    layout->addWidget(m_autoPreviewCheck);

    // 校色强度滑块
    auto* strengthTop = new QHBoxLayout();
    strengthTop->setContentsMargins(0, 0, 0, 0);
    auto* strengthTitle = new QLabel(QStringLiteral("校色强度"), page);
    strengthTitle->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_autoStrengthValueLabel = new QLabel(QStringLiteral("100%"), page);
    m_autoStrengthValueLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
    strengthTop->addWidget(strengthTitle);
    strengthTop->addStretch(1);
    strengthTop->addWidget(m_autoStrengthValueLabel);
    layout->addLayout(strengthTop);

    m_autoStrengthSlider = new QSlider(Qt::Horizontal, page);
    m_autoStrengthSlider->setObjectName(QStringLiteral("autoColorStrengthSlider"));
    m_autoStrengthSlider->setRange(0, 100);
    m_autoStrengthSlider->setValue(100);
    layout->addWidget(m_autoStrengthSlider);

    // 合并烘焙到当前图层 + 清除校色
    m_autoBakeBtn = new QPushButton(QStringLiteral("合并应用到图层"), page);
    m_autoBakeBtn->setObjectName(QStringLiteral("autoColorBakeButton"));
    m_autoBakeBtn->setProperty("role", QStringLiteral("inspectorAction"));
    m_autoBakeBtn->setToolTip(QStringLiteral("将当前 3D LUT 校色结果写入活动像素图层（支持 Ctrl+Z 一步撤销）"));
    m_autoBakeBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_autoBakeBtn);

    m_autoClearBtn = new QPushButton(QStringLiteral("清除校色"), page);
    m_autoClearBtn->setObjectName(QStringLiteral("autoColorClearButton"));
    m_autoClearBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_autoClearBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_autoClearBtn);

    auto* hintLbl = new QLabel(
        QStringLiteral("点击色卡对照中的任意色块，可实时微调对应色域的校色效果。"),
        page);
    hintLbl->setWordWrap(true);
    hintLbl->setStyleSheet(QStringLiteral("color: #969696; font-size: 11px; background: transparent;"));
    layout->addWidget(hintLbl);

    // 信号绑定
    connect(m_autoStandardCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_syncingAutoColor) {
            return;
        }
        m_autoOptions.standard = (idx == 1)
            ? algo::ColorCardStandard::ColorCheckerClassicLegacy
            : algo::ColorCardStandard::CalibriteClassicNew;
        if (m_autoSwatchGrid) {
            m_autoSwatchGrid->setStandard(m_autoOptions.standard);
        }
        refreshAutoColorPatchEditor();
        emit autoColorOptionsChanged(m_autoOptions);
    });
    connect(m_autoRefImgBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::autoColorReferenceImageRequested);
    connect(m_autoSwatchGrid, &ColorCardSwatchGridWidget::patchSelected, this, [this](int patchIdx) {
        selectAutoColorPatch(patchIdx);
        emit autoColorPatchSelected(patchIdx);
    });
    connect(m_autoPatchResetBtn, &QPushButton::clicked, this, [this]() {
        if (m_autoSelectedPatch >= 0 && m_autoSelectedPatch < 24) {
            emit autoColorResetPatchRequested(m_autoSelectedPatch);
        }
    });
    connect(m_autoPreviewCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingAutoColor) {
            emit autoColorPreviewToggled(checked);
        }
    });
    connect(m_autoStrengthSlider, &QSlider::valueChanged, this, [this](int val) {
        if (m_autoStrengthValueLabel) {
            m_autoStrengthValueLabel->setText(QStringLiteral("%1%").arg(val));
        }
        if (!m_syncingAutoColor) {
            emit autoColorStrengthChanged(val);
        }
    });
    connect(m_autoBakeBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::autoColorBakeRequested);
    connect(m_autoClearBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::autoColorClearRequested);

    syncAutoColorButtons();
    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createManualColorPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(7);

    layout->addWidget(createSectionTitle(QStringLiteral("调色"), page));

    // 1. 预览开关
    m_cgPreviewCheck = new QCheckBox(QStringLiteral("预览调色"), page);
    m_cgPreviewCheck->setObjectName(QStringLiteral("colorGradingPreviewCheck"));
    m_cgPreviewCheck->setChecked(true);
    layout->addWidget(m_cgPreviewCheck);

    // 2. 非破坏性调整图层栈
    auto* stackHeader = new QLabel(QStringLiteral("非破坏性调整图层"), page);
    stackHeader->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; font-weight: 600; background: transparent;"));
    layout->addWidget(stackHeader);

    auto* addGrid = new QGridLayout();
    addGrid->setContentsMargins(0, 0, 0, 0);
    addGrid->setHorizontalSpacing(5);
    addGrid->setVerticalSpacing(5);

    auto makeAddBtn = [&](const QString& text, const QString& objName, algo::ColorGradingLayerType type) {
        auto* btn = new QPushButton(text, page);
        btn->setObjectName(objName);
        btn->setProperty("role", QStringLiteral("inspectorSecondary"));
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, type]() {
            emit colorGradingAddLayerRequested(type);
        });
        return btn;
    };

    addGrid->addWidget(makeAddBtn(QStringLiteral("+ 亮度/对比度"), QStringLiteral("colorGradingAddBcButton"), algo::ColorGradingLayerType::BrightnessContrast), 0, 0);
    addGrid->addWidget(makeAddBtn(QStringLiteral("+ 曲线"), QStringLiteral("colorGradingAddCurvesButton"), algo::ColorGradingLayerType::Curves), 0, 1);
    addGrid->addWidget(makeAddBtn(QStringLiteral("+ 色相/饱和度"), QStringLiteral("colorGradingAddHsButton"), algo::ColorGradingLayerType::HueSaturation), 1, 0);
    addGrid->addWidget(makeAddBtn(QStringLiteral("+ 可选颜色"), QStringLiteral("colorGradingAddScButton"), algo::ColorGradingLayerType::SelectiveColor), 1, 1);
    layout->addLayout(addGrid);

    auto* stdStackBtn = new QPushButton(QStringLiteral("一键标准调色组"), page);
    stdStackBtn->setObjectName(QStringLiteral("colorGradingStandardStackButton"));
    stdStackBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    stdStackBtn->setToolTip(QStringLiteral("一键建立 PS 标准四段式非破坏性调色栈：曲线 + 亮度/对比度 + 色相/饱和度 + 可选颜色"));
    stdStackBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(stdStackBtn);

    m_cgLayerList = new QListWidget(page);
    m_cgLayerList->setObjectName(QStringLiteral("colorGradingLayerList"));
    m_cgLayerList->setFixedHeight(112);
    m_cgLayerList->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(m_cgLayerList);

    auto* orderRow = new QHBoxLayout();
    orderRow->setContentsMargins(0, 0, 0, 0);
    orderRow->setSpacing(5);
    m_cgMoveUpBtn = new QPushButton(QStringLiteral("上移"), page);
    m_cgMoveUpBtn->setObjectName(QStringLiteral("colorGradingMoveUpButton"));
    m_cgMoveUpBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_cgMoveUpBtn->setCursor(Qt::PointingHandCursor);

    m_cgMoveDownBtn = new QPushButton(QStringLiteral("下移"), page);
    m_cgMoveDownBtn->setObjectName(QStringLiteral("colorGradingMoveDownButton"));
    m_cgMoveDownBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_cgMoveDownBtn->setCursor(Qt::PointingHandCursor);

    m_cgDeleteLayerBtn = new QPushButton(QStringLiteral("删除"), page);
    m_cgDeleteLayerBtn->setObjectName(QStringLiteral("colorGradingDeleteLayerButton"));
    m_cgDeleteLayerBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_cgDeleteLayerBtn->setCursor(Qt::PointingHandCursor);

    orderRow->addWidget(m_cgMoveUpBtn, 1);
    orderRow->addWidget(m_cgMoveDownBtn, 1);
    orderRow->addWidget(m_cgDeleteLayerBtn, 1);
    layout->addLayout(orderRow);

    // 辅助函数：构建适配 214px 窄栏的紧凑「标题 + 数值框 + 全宽滑块」行
    auto addCompactSliderRow = [](QVBoxLayout* parentLay,
                                  QWidget* parentWidget,
                                  const QString& labelText,
                                  const QString& sliderObjName,
                                  const QString& spinObjName,
                                  int minV,
                                  int maxV,
                                  int initV,
                                  const QString& suffix,
                                  QSlider*& sliderOut,
                                  QSpinBox*& spinOut) {
        auto* top = new QHBoxLayout();
        top->setContentsMargins(0, 0, 0, 0);
        top->setSpacing(4);
        auto* title = new QLabel(labelText, parentWidget);
        title->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 11px; background: transparent;"));
        spinOut = new QSpinBox(parentWidget);
        spinOut->setObjectName(spinObjName);
        spinOut->setRange(minV, maxV);
        spinOut->setValue(initV);
        spinOut->setSuffix(suffix);
        spinOut->setButtonSymbols(QAbstractSpinBox::NoButtons);
        spinOut->setAlignment(Qt::AlignRight);
        spinOut->setFixedWidth(54);
        spinOut->setFixedHeight(22);
        top->addWidget(title);
        top->addStretch(1);
        top->addWidget(spinOut);
        parentLay->addLayout(top);

        sliderOut = new QSlider(Qt::Horizontal, parentWidget);
        sliderOut->setObjectName(sliderObjName);
        sliderOut->setRange(minV, maxV);
        sliderOut->setValue(initV);
        parentLay->addWidget(sliderOut);
    };

    // 3. 当前调整层不透明度
    addCompactSliderRow(
        layout,
        page,
        QStringLiteral("调整层不透明度"),
        QStringLiteral("colorGradingOpacitySlider"),
        QStringLiteral("colorGradingOpacitySpin"),
        0,
        100,
        100,
        QStringLiteral("%"),
        m_cgOpacitySlider,
        m_cgOpacitySpin);

    // 4. 动态参数编辑器卡片
    auto* editorBox = new QWidget(page);
    editorBox->setObjectName(QStringLiteral("colorGradingEditorBox"));
    auto* editorBoxLay = new QVBoxLayout(editorBox);
    editorBoxLay->setContentsMargins(7, 7, 7, 7);
    editorBoxLay->setSpacing(0);

    m_cgEditorStack = new QStackedWidget(editorBox);
    m_cgEditorStack->setObjectName(QStringLiteral("colorGradingEditorStack"));
    m_cgEditorStack->setMinimumWidth(0);

    // Page 0: 空态提示
    {
        auto* emptyW = new QWidget(m_cgEditorStack);
        auto* emptyL = new QVBoxLayout(emptyW);
        emptyL->setContentsMargins(2, 6, 2, 6);
        auto* emptyLbl = new QLabel(
            QStringLiteral("请点击上方按钮添加非破坏性调色图层，或点击「一键标准调色组」开始调色。"),
            emptyW);
        emptyLbl->setWordWrap(true);
        emptyLbl->setStyleSheet(QStringLiteral("color: #9A9A9A; font-size: 11px; background: transparent;"));
        emptyL->addWidget(emptyLbl);
        m_cgEditorStack->addWidget(emptyW);
    }

    // Page 1: 亮度/对比度
    {
        auto* bcW = new QWidget(m_cgEditorStack);
        auto* bcL = new QVBoxLayout(bcW);
        bcL->setContentsMargins(0, 0, 0, 0);
        bcL->setSpacing(6);

        addCompactSliderRow(
            bcL, bcW, QStringLiteral("亮度"),
            QStringLiteral("colorGradingBcBrightnessSlider"),
            QStringLiteral("colorGradingBcBrightnessSpin"),
            -150, 150, 0, QString(),
            m_cgBcBrightnessSlider, m_cgBcBrightnessSpin);

        addCompactSliderRow(
            bcL, bcW, QStringLiteral("对比度"),
            QStringLiteral("colorGradingBcContrastSlider"),
            QStringLiteral("colorGradingBcContrastSpin"),
            -50, 100, 0, QString(),
            m_cgBcContrastSlider, m_cgBcContrastSpin);

        m_cgBcLegacyCheck = new QCheckBox(QStringLiteral("使用旧版 (线性算法)"), bcW);
        m_cgBcLegacyCheck->setObjectName(QStringLiteral("colorGradingBcLegacyCheck"));
        bcL->addWidget(m_cgBcLegacyCheck);

        auto* resetBcBtn = new QPushButton(QStringLiteral("重置亮度/对比度"), bcW);
        resetBcBtn->setObjectName(QStringLiteral("colorGradingBcResetButton"));
        resetBcBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
        resetBcBtn->setCursor(Qt::PointingHandCursor);
        bcL->addWidget(resetBcBtn);

        connect(resetBcBtn, &QPushButton::clicked, this, [this]() {
            if (auto* layer = findSelectedColorGradingLayer(); layer && layer->type == algo::ColorGradingLayerType::BrightnessContrast) {
                layer->brightnessContrast = algo::BrightnessContrastParams{};
                syncColorGradingEditorFromSelection();
                updateSelectedColorGradingListItemText();
                emit colorGradingLayerUpdated(*layer);
            }
        });

        m_cgEditorStack->addWidget(bcW);
    }

    // Page 2: 曲线
    {
        auto* curW = new QWidget(m_cgEditorStack);
        auto* curL = new QVBoxLayout(curW);
        curL->setContentsMargins(0, 0, 0, 0);
        curL->setSpacing(6);

        m_cgCurveChannelCombo = new QComboBox(curW);
        m_cgCurveChannelCombo->setObjectName(QStringLiteral("colorGradingCurveChannelCombo"));
        for (int i = 0; i < 4; ++i) {
            m_cgCurveChannelCombo->addItem(algo::curveChannelName(static_cast<algo::CurveChannel>(i)), i);
        }
        curL->addWidget(m_cgCurveChannelCombo);

        m_cgCurveEditor = new CurveEditorWidget(curW);
        m_cgCurveEditor->setObjectName(QStringLiteral("colorGradingCurveEditor"));
        curL->addWidget(m_cgCurveEditor);

        auto* ioRow = new QHBoxLayout();
        ioRow->setContentsMargins(0, 0, 0, 0);
        ioRow->setSpacing(4);
        auto* inLbl = new QLabel(QStringLiteral("输入"), curW);
        inLbl->setStyleSheet(QStringLiteral("color: #BEBEBE; font-size: 11px; background: transparent;"));
        m_cgCurveInSpin = new QSpinBox(curW);
        m_cgCurveInSpin->setObjectName(QStringLiteral("colorGradingCurveInSpin"));
        m_cgCurveInSpin->setRange(0, 255);
        m_cgCurveInSpin->setButtonSymbols(QAbstractSpinBox::NoButtons);
        m_cgCurveInSpin->setAlignment(Qt::AlignRight);
        m_cgCurveInSpin->setFixedWidth(44);
        m_cgCurveInSpin->setFixedHeight(22);
        m_cgCurveInSpin->setEnabled(false);

        auto* outLbl = new QLabel(QStringLiteral("输出"), curW);
        outLbl->setStyleSheet(QStringLiteral("color: #BEBEBE; font-size: 11px; background: transparent;"));
        m_cgCurveOutSpin = new QSpinBox(curW);
        m_cgCurveOutSpin->setObjectName(QStringLiteral("colorGradingCurveOutSpin"));
        m_cgCurveOutSpin->setRange(0, 255);
        m_cgCurveOutSpin->setButtonSymbols(QAbstractSpinBox::NoButtons);
        m_cgCurveOutSpin->setAlignment(Qt::AlignRight);
        m_cgCurveOutSpin->setFixedWidth(44);
        m_cgCurveOutSpin->setFixedHeight(22);
        m_cgCurveOutSpin->setEnabled(false);

        ioRow->addWidget(inLbl);
        ioRow->addWidget(m_cgCurveInSpin);
        ioRow->addStretch(1);
        ioRow->addWidget(outLbl);
        ioRow->addWidget(m_cgCurveOutSpin);
        curL->addLayout(ioRow);

        auto* curBtnRow = new QHBoxLayout();
        curBtnRow->setContentsMargins(0, 0, 0, 0);
        curBtnRow->setSpacing(5);
        m_cgCurveDeletePtBtn = new QPushButton(QStringLiteral("删控制点"), curW);
        m_cgCurveDeletePtBtn->setObjectName(QStringLiteral("colorGradingCurveDeletePtButton"));
        m_cgCurveDeletePtBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
        m_cgCurveDeletePtBtn->setEnabled(false);
        m_cgCurveDeletePtBtn->setCursor(Qt::PointingHandCursor);

        auto* resetCurveBtn = new QPushButton(QStringLiteral("重置通道"), curW);
        resetCurveBtn->setObjectName(QStringLiteral("colorGradingCurveResetChannelButton"));
        resetCurveBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
        resetCurveBtn->setCursor(Qt::PointingHandCursor);

        curBtnRow->addWidget(m_cgCurveDeletePtBtn, 1);
        curBtnRow->addWidget(resetCurveBtn, 1);
        curL->addLayout(curBtnRow);

        connect(m_cgCurveDeletePtBtn, &QPushButton::clicked, this, [this]() {
            if (m_cgCurveEditor) {
                m_cgCurveEditor->deleteSelectedPoint();
            }
        });
        connect(resetCurveBtn, &QPushButton::clicked, this, [this]() {
            auto* layer = findSelectedColorGradingLayer();
            if (!layer || layer->type != algo::ColorGradingLayerType::Curves) {
                return;
            }
            const auto ch = static_cast<algo::CurveChannel>(std::clamp(m_cgCurveChannelCombo->currentIndex(), 0, 3));
            layer->curves.points(ch) = {{0, 0}, {255, 255}};
            syncColorGradingEditorFromSelection();
            refreshColorGradingChannelMarkers();
            updateSelectedColorGradingListItemText();
            emit colorGradingLayerUpdated(*layer);
        });

        m_cgEditorStack->addWidget(curW);
    }

    // Page 3: 色相/饱和度
    {
        auto* hsW = new QWidget(m_cgEditorStack);
        auto* hsL = new QVBoxLayout(hsW);
        hsL->setContentsMargins(0, 0, 0, 0);
        hsL->setSpacing(6);

        m_cgHsChannelCombo = new QComboBox(hsW);
        m_cgHsChannelCombo->setObjectName(QStringLiteral("colorGradingHsChannelCombo"));
        for (int i = 0; i < 7; ++i) {
            m_cgHsChannelCombo->addItem(algo::hueSatChannelName(static_cast<algo::HueSatChannel>(i)), i);
        }
        hsL->addWidget(m_cgHsChannelCombo);

        m_cgHueRangeSlider = new HueRangeSliderWidget(hsW);
        m_cgHueRangeSlider->setObjectName(QStringLiteral("colorGradingHueRangeSlider"));
        hsL->addWidget(m_cgHueRangeSlider);

        addCompactSliderRow(
            hsL, hsW, QStringLiteral("色相"),
            QStringLiteral("colorGradingHsHueSlider"),
            QStringLiteral("colorGradingHsHueSpin"),
            -180, 180, 0, QStringLiteral("°"),
            m_cgHsHueSlider, m_cgHsHueSpin);

        addCompactSliderRow(
            hsL, hsW, QStringLiteral("饱和度"),
            QStringLiteral("colorGradingHsSatSlider"),
            QStringLiteral("colorGradingHsSatSpin"),
            -100, 100, 0, QString(),
            m_cgHsSatSlider, m_cgHsSatSpin);

        addCompactSliderRow(
            hsL, hsW, QStringLiteral("明度"),
            QStringLiteral("colorGradingHsLightSlider"),
            QStringLiteral("colorGradingHsLightSpin"),
            -100, 100, 0, QString(),
            m_cgHsLightSlider, m_cgHsLightSpin);

        auto* resetHsBtn = new QPushButton(QStringLiteral("重置当前色系"), hsW);
        resetHsBtn->setObjectName(QStringLiteral("colorGradingHsResetChannelButton"));
        resetHsBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
        resetHsBtn->setCursor(Qt::PointingHandCursor);
        hsL->addWidget(resetHsBtn);

        connect(resetHsBtn, &QPushButton::clicked, this, [this]() {
            auto* layer = findSelectedColorGradingLayer();
            if (!layer || layer->type != algo::ColorGradingLayerType::HueSaturation) {
                return;
            }
            const auto ch = static_cast<algo::HueSatChannel>(std::clamp(m_cgHsChannelCombo->currentIndex(), 0, 6));
            layer->hueSaturation.channel(ch) = algo::HueSatChannelValues{};
            syncColorGradingEditorFromSelection();
            refreshColorGradingChannelMarkers();
            updateSelectedColorGradingListItemText();
            emit colorGradingLayerUpdated(*layer);
        });

        m_cgEditorStack->addWidget(hsW);
    }

    // Page 4: 可选颜色
    {
        auto* scW = new QWidget(m_cgEditorStack);
        auto* scL = new QVBoxLayout(scW);
        scL->setContentsMargins(0, 0, 0, 0);
        scL->setSpacing(6);

        m_cgScChannelCombo = new QComboBox(scW);
        m_cgScChannelCombo->setObjectName(QStringLiteral("colorGradingScChannelCombo"));
        for (int i = 0; i < 9; ++i) {
            m_cgScChannelCombo->addItem(algo::selectiveColorChannelName(static_cast<algo::SelectiveColorChannel>(i)), i);
        }
        scL->addWidget(m_cgScChannelCombo);

        addCompactSliderRow(
            scL, scW, QStringLiteral("青色 (C)"),
            QStringLiteral("colorGradingScCyanSlider"),
            QStringLiteral("colorGradingScCyanSpin"),
            -100, 100, 0, QStringLiteral("%"),
            m_cgScCyanSlider, m_cgScCyanSpin);

        addCompactSliderRow(
            scL, scW, QStringLiteral("洋红 (M)"),
            QStringLiteral("colorGradingScMagentaSlider"),
            QStringLiteral("colorGradingScMagentaSpin"),
            -100, 100, 0, QStringLiteral("%"),
            m_cgScMagentaSlider, m_cgScMagentaSpin);

        addCompactSliderRow(
            scL, scW, QStringLiteral("黄色 (Y)"),
            QStringLiteral("colorGradingScYellowSlider"),
            QStringLiteral("colorGradingScYellowSpin"),
            -100, 100, 0, QStringLiteral("%"),
            m_cgScYellowSlider, m_cgScYellowSpin);

        addCompactSliderRow(
            scL, scW, QStringLiteral("黑色 (K)"),
            QStringLiteral("colorGradingScBlackSlider"),
            QStringLiteral("colorGradingScBlackSpin"),
            -100, 100, 0, QStringLiteral("%"),
            m_cgScBlackSlider, m_cgScBlackSpin);

        auto* methodRow = new QHBoxLayout();
        methodRow->setContentsMargins(0, 2, 0, 2);
        methodRow->setSpacing(8);
        m_cgScRelativeRadio = new QRadioButton(QStringLiteral("相对"), scW);
        m_cgScRelativeRadio->setObjectName(QStringLiteral("colorGradingScRelativeRadio"));
        m_cgScRelativeRadio->setChecked(true);
        m_cgScAbsoluteRadio = new QRadioButton(QStringLiteral("绝对"), scW);
        m_cgScAbsoluteRadio->setObjectName(QStringLiteral("colorGradingScAbsoluteRadio"));
        methodRow->addWidget(m_cgScRelativeRadio, 1);
        methodRow->addWidget(m_cgScAbsoluteRadio, 1);
        scL->addLayout(methodRow);

        auto* resetScBtn = new QPushButton(QStringLiteral("重置当前颜色"), scW);
        resetScBtn->setObjectName(QStringLiteral("colorGradingScResetChannelButton"));
        resetScBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
        resetScBtn->setCursor(Qt::PointingHandCursor);
        scL->addWidget(resetScBtn);

        connect(resetScBtn, &QPushButton::clicked, this, [this]() {
            auto* layer = findSelectedColorGradingLayer();
            if (!layer || layer->type != algo::ColorGradingLayerType::SelectiveColor) {
                return;
            }
            const auto ch = static_cast<algo::SelectiveColorChannel>(std::clamp(m_cgScChannelCombo->currentIndex(), 0, 8));
            layer->selectiveColor.channel(ch) = algo::SelectiveColorChannelValues{};
            syncColorGradingEditorFromSelection();
            refreshColorGradingChannelMarkers();
            updateSelectedColorGradingListItemText();
            emit colorGradingLayerUpdated(*layer);
        });

        m_cgEditorStack->addWidget(scW);
    }

    editorBoxLay->addWidget(m_cgEditorStack);
    layout->addWidget(editorBox);

    // 5. 底部烘焙应用与清空操作（无导入/导出配置）
    m_cgBakeBtn = new QPushButton(QStringLiteral("合并应用到图层"), page);
    m_cgBakeBtn->setObjectName(QStringLiteral("colorGradingBakeButton"));
    m_cgBakeBtn->setProperty("role", QStringLiteral("inspectorAction"));
    m_cgBakeBtn->setToolTip(QStringLiteral("将当前全部启用的调色调整层精确写入活动像素图层（支持 Ctrl+Z 一步撤销）"));
    m_cgBakeBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_cgBakeBtn);

    m_cgClearBtn = new QPushButton(QStringLiteral("清空全部调色"), page);
    m_cgClearBtn->setObjectName(QStringLiteral("colorGradingClearButton"));
    m_cgClearBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_cgClearBtn->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_cgClearBtn);

    // === 信号绑定 ===
    connect(m_cgPreviewCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_syncingColorGrading) {
            m_cgStack.previewEnabled = checked;
            syncColorGradingActionStates();
            emit colorGradingPreviewToggled(checked);
        }
    });
    connect(stdStackBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::colorGradingStandardStackRequested);

    connect(m_cgLayerList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_syncingColorGrading) {
            return;
        }
        if (row >= 0 && row < m_cgLayerList->count()) {
            m_cgSelectedLayerId = m_cgLayerList->item(row)->data(Qt::UserRole).toString();
        } else {
            m_cgSelectedLayerId.clear();
        }
        syncColorGradingEditorFromSelection();
        syncColorGradingActionStates();
    });

    connect(m_cgLayerList, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (m_syncingColorGrading || !item) {
            return;
        }
        const QString id = item->data(Qt::UserRole).toString();
        const bool enabled = (item->checkState() == Qt::Checked);
        for (auto& layer : m_cgStack.layers) {
            if (layer.id == id) {
                if (layer.enabled != enabled) {
                    layer.enabled = enabled;
                    syncColorGradingActionStates();
                    emit colorGradingLayerEnabledChanged(id, enabled);
                }
                break;
            }
        }
    });

    connect(m_cgMoveUpBtn, &QPushButton::clicked, this, [this]() {
        if (!m_cgSelectedLayerId.isEmpty()) {
            emit colorGradingLayerMoveRequested(m_cgSelectedLayerId, +1);
        }
    });
    connect(m_cgMoveDownBtn, &QPushButton::clicked, this, [this]() {
        if (!m_cgSelectedLayerId.isEmpty()) {
            emit colorGradingLayerMoveRequested(m_cgSelectedLayerId, -1);
        }
    });
    connect(m_cgDeleteLayerBtn, &QPushButton::clicked, this, [this]() {
        if (!m_cgSelectedLayerId.isEmpty()) {
            emit colorGradingLayerRemoveRequested(m_cgSelectedLayerId);
        }
    });

    // 双向绑定「滑块 ↔ 数值框」并推送选定调整层更新
    auto bindSliderSpinPair = [this](QSlider* slider, QSpinBox* spin, auto applyValueFn) {
        connect(slider, &QSlider::valueChanged, this, [this, spin, applyValueFn](int val) {
            if (m_syncingColorGrading) {
                return;
            }
            {
                const QSignalBlocker blocker(spin);
                spin->setValue(val);
            }
            if (auto* layer = findSelectedColorGradingLayer()) {
                applyValueFn(*layer, val);
                updateSelectedColorGradingListItemText();
                refreshColorGradingChannelMarkers();
                syncColorGradingActionStates();
                emit colorGradingLayerUpdated(*layer);
            }
        });
        connect(spin, qOverload<int>(&QSpinBox::valueChanged), this, [this, slider, applyValueFn](int val) {
            if (m_syncingColorGrading) {
                return;
            }
            {
                const QSignalBlocker blocker(slider);
                slider->setValue(val);
            }
            if (auto* layer = findSelectedColorGradingLayer()) {
                applyValueFn(*layer, val);
                updateSelectedColorGradingListItemText();
                refreshColorGradingChannelMarkers();
                syncColorGradingActionStates();
                emit colorGradingLayerUpdated(*layer);
            }
        });
    };

    bindSliderSpinPair(m_cgOpacitySlider, m_cgOpacitySpin, [](algo::ColorGradingLayer& l, int v) {
        l.opacity = std::clamp(v, 0, 100);
    });

    // 亮度/对比度
    bindSliderSpinPair(m_cgBcBrightnessSlider, m_cgBcBrightnessSpin, [](algo::ColorGradingLayer& l, int v) {
        if (l.type == algo::ColorGradingLayerType::BrightnessContrast) {
            l.brightnessContrast.brightness = std::clamp(v, -150, 150);
        }
    });
    bindSliderSpinPair(m_cgBcContrastSlider, m_cgBcContrastSpin, [](algo::ColorGradingLayer& l, int v) {
        if (l.type == algo::ColorGradingLayerType::BrightnessContrast) {
            l.brightnessContrast.contrast = std::clamp(v, -50, 100);
        }
    });
    connect(m_cgBcLegacyCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_syncingColorGrading) {
            return;
        }
        if (auto* layer = findSelectedColorGradingLayer();
            layer && layer->type == algo::ColorGradingLayerType::BrightnessContrast) {
            layer->brightnessContrast.useLegacy = checked;
            emit colorGradingLayerUpdated(*layer);
        }
    });

    // 曲线
    connect(m_cgCurveChannelCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_syncingColorGrading) {
            syncColorGradingEditorFromSelection();
        }
    });
    auto onCurvePointsEdited = [this](const std::vector<algo::CurvePoint>& pts) {
        if (m_syncingColorGrading) {
            return;
        }
        auto* layer = findSelectedColorGradingLayer();
        if (!layer || layer->type != algo::ColorGradingLayerType::Curves) {
            return;
        }
        const auto ch = static_cast<algo::CurveChannel>(std::clamp(m_cgCurveChannelCombo->currentIndex(), 0, 3));
        layer->curves.points(ch) = pts;
        updateSelectedColorGradingListItemText();
        refreshColorGradingChannelMarkers();
        syncColorGradingActionStates();
        emit colorGradingLayerUpdated(*layer);
    };
    connect(m_cgCurveEditor, &CurveEditorWidget::pointsPreviewChanged, this, onCurvePointsEdited);
    connect(m_cgCurveEditor, &CurveEditorWidget::pointsCommitted, this, onCurvePointsEdited);
    connect(m_cgCurveEditor, &CurveEditorWidget::selectedPointChanged, this, [this](int index, int x, int y, bool deletable) {
        const QSignalBlocker bIn(m_cgCurveInSpin);
        const QSignalBlocker bOut(m_cgCurveOutSpin);
        const bool valid = (index >= 0);
        m_cgCurveInSpin->setEnabled(valid);
        m_cgCurveOutSpin->setEnabled(valid);
        m_cgCurveDeletePtBtn->setEnabled(deletable);
        if (valid) {
            m_cgCurveInSpin->setValue(x);
            m_cgCurveOutSpin->setValue(y);
        }
    });
    auto onCurveSpinEdited = [this](int) {
        if (m_syncingColorGrading || !m_cgCurveEditor || m_cgCurveEditor->selectedIndex() < 0) {
            return;
        }
        m_cgCurveEditor->setSelectedPointCoords(m_cgCurveInSpin->value(), m_cgCurveOutSpin->value());
    };
    connect(m_cgCurveInSpin, qOverload<int>(&QSpinBox::valueChanged), this, onCurveSpinEdited);
    connect(m_cgCurveOutSpin, qOverload<int>(&QSpinBox::valueChanged), this, onCurveSpinEdited);

    // 色相/饱和度
    connect(m_cgHsChannelCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_syncingColorGrading) {
            syncColorGradingEditorFromSelection();
        }
    });
    bindSliderSpinPair(m_cgHsHueSlider, m_cgHsHueSpin, [this](algo::ColorGradingLayer& l, int v) {
        if (l.type != algo::ColorGradingLayerType::HueSaturation) {
            return;
        }
        const auto ch = static_cast<algo::HueSatChannel>(std::clamp(m_cgHsChannelCombo->currentIndex(), 0, 6));
        auto& cv = l.hueSaturation.channel(ch);
        cv.hue = std::clamp(v, -180, 180);
        if (m_cgHueRangeSlider) {
            m_cgHueRangeSlider->setAdjustmentPreview(cv.hue, cv.saturation, cv.lightness);
        }
    });
    bindSliderSpinPair(m_cgHsSatSlider, m_cgHsSatSpin, [this](algo::ColorGradingLayer& l, int v) {
        if (l.type != algo::ColorGradingLayerType::HueSaturation) {
            return;
        }
        const auto ch = static_cast<algo::HueSatChannel>(std::clamp(m_cgHsChannelCombo->currentIndex(), 0, 6));
        auto& cv = l.hueSaturation.channel(ch);
        cv.saturation = std::clamp(v, -100, 100);
        if (m_cgHueRangeSlider) {
            m_cgHueRangeSlider->setAdjustmentPreview(cv.hue, cv.saturation, cv.lightness);
        }
    });
    bindSliderSpinPair(m_cgHsLightSlider, m_cgHsLightSpin, [this](algo::ColorGradingLayer& l, int v) {
        if (l.type != algo::ColorGradingLayerType::HueSaturation) {
            return;
        }
        const auto ch = static_cast<algo::HueSatChannel>(std::clamp(m_cgHsChannelCombo->currentIndex(), 0, 6));
        auto& cv = l.hueSaturation.channel(ch);
        cv.lightness = std::clamp(v, -100, 100);
        if (m_cgHueRangeSlider) {
            m_cgHueRangeSlider->setAdjustmentPreview(cv.hue, cv.saturation, cv.lightness);
        }
    });
    auto onHueRangeEdited = [this](const algo::HueRange& range) {
        if (m_syncingColorGrading) {
            return;
        }
        auto* layer = findSelectedColorGradingLayer();
        if (!layer || layer->type != algo::ColorGradingLayerType::HueSaturation) {
            return;
        }
        const auto ch = static_cast<algo::HueSatChannel>(std::clamp(m_cgHsChannelCombo->currentIndex(), 0, 6));
        if (ch == algo::HueSatChannel::Master) {
            return;
        }
        auto& cv = layer->hueSaturation.channel(ch);
        cv.hasCustomRange = true;
        cv.range = range;
        emit colorGradingLayerUpdated(*layer);
    };
    connect(m_cgHueRangeSlider, &HueRangeSliderWidget::rangePreviewChanged, this, onHueRangeEdited);
    connect(m_cgHueRangeSlider, &HueRangeSliderWidget::rangeCommitted, this, onHueRangeEdited);

    // 可选颜色
    connect(m_cgScChannelCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_syncingColorGrading) {
            syncColorGradingEditorFromSelection();
        }
    });
    bindSliderSpinPair(m_cgScCyanSlider, m_cgScCyanSpin, [this](algo::ColorGradingLayer& l, int v) {
        if (l.type == algo::ColorGradingLayerType::SelectiveColor) {
            const auto ch = static_cast<algo::SelectiveColorChannel>(std::clamp(m_cgScChannelCombo->currentIndex(), 0, 8));
            l.selectiveColor.channel(ch).cyan = std::clamp(v, -100, 100);
        }
    });
    bindSliderSpinPair(m_cgScMagentaSlider, m_cgScMagentaSpin, [this](algo::ColorGradingLayer& l, int v) {
        if (l.type == algo::ColorGradingLayerType::SelectiveColor) {
            const auto ch = static_cast<algo::SelectiveColorChannel>(std::clamp(m_cgScChannelCombo->currentIndex(), 0, 8));
            l.selectiveColor.channel(ch).magenta = std::clamp(v, -100, 100);
        }
    });
    bindSliderSpinPair(m_cgScYellowSlider, m_cgScYellowSpin, [this](algo::ColorGradingLayer& l, int v) {
        if (l.type == algo::ColorGradingLayerType::SelectiveColor) {
            const auto ch = static_cast<algo::SelectiveColorChannel>(std::clamp(m_cgScChannelCombo->currentIndex(), 0, 8));
            l.selectiveColor.channel(ch).yellow = std::clamp(v, -100, 100);
        }
    });
    bindSliderSpinPair(m_cgScBlackSlider, m_cgScBlackSpin, [this](algo::ColorGradingLayer& l, int v) {
        if (l.type == algo::ColorGradingLayerType::SelectiveColor) {
            const auto ch = static_cast<algo::SelectiveColorChannel>(std::clamp(m_cgScChannelCombo->currentIndex(), 0, 8));
            l.selectiveColor.channel(ch).black = std::clamp(v, -100, 100);
        }
    });
    auto onScMethodToggled = [this](bool) {
        if (m_syncingColorGrading) {
            return;
        }
        if (auto* layer = findSelectedColorGradingLayer();
            layer && layer->type == algo::ColorGradingLayerType::SelectiveColor) {
            layer->selectiveColor.absolute = m_cgScAbsoluteRadio->isChecked();
            emit colorGradingLayerUpdated(*layer);
        }
    };
    connect(m_cgScRelativeRadio, &QRadioButton::toggled, this, onScMethodToggled);
    connect(m_cgScAbsoluteRadio, &QRadioButton::toggled, this, onScMethodToggled);

    connect(m_cgBakeBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::colorGradingBakeRequested);
    connect(m_cgClearBtn, &QPushButton::clicked, this, &PropertyInspectorPanel::colorGradingClearRequested);

    switchColorGradingEditorPage(0);
    syncColorGradingActionStates();
    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createLayerExtractPage()
{
    auto* page = new QWidget(m_pages);
    page->setObjectName(QStringLiteral("layerExtractPage"));
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(9);

    layout->addWidget(createSectionTitle(QStringLiteral("分层提取"), page));

    auto makeSubTitle = [page](const QString& text) {
        auto* lbl = new QLabel(text, page);
        lbl->setStyleSheet(QStringLiteral(
            "color: #BDBDBD; font-size: 11px; font-weight: 600; padding-top: 2px; background: transparent;"));
        return lbl;
    };

    // 1. 公共参数（提取来源、灵敏度、边缘柔和度）
    auto* srcRow = new QHBoxLayout();
    srcRow->setContentsMargins(0, 0, 0, 0);
    srcRow->setSpacing(6);
    auto* srcLbl = new QLabel(QStringLiteral("提取来源"), page);
    srcLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_extractSourceCombo = new QComboBox(page);
    m_extractSourceCombo->setObjectName(QStringLiteral("layerExtractSourceCombo"));
    m_extractSourceCombo->addItem(QStringLiteral("合并可见图层 (推荐)"));
    m_extractSourceCombo->addItem(QStringLiteral("仅当前活动图层"));
    srcRow->addWidget(srcLbl);
    srcRow->addWidget(m_extractSourceCombo, 1);
    layout->addLayout(srcRow);

    auto makeLabeledSlider = [page](
                                 const QString& title,
                                 const QString& objName,
                                 int initVal,
                                 QSlider*& sliderOut,
                                 QLabel*& valueOut) {
        auto* box = new QWidget(page);
        auto* v = new QVBoxLayout(box);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(3);

        auto* top = new QHBoxLayout();
        top->setContentsMargins(0, 0, 0, 0);
        auto* tLbl = new QLabel(title, box);
        tLbl->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
        valueOut = new QLabel(QStringLiteral("%1%").arg(initVal), box);
        valueOut->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 11px; background: transparent;"));
        top->addWidget(tLbl);
        top->addStretch(1);
        top->addWidget(valueOut);

        sliderOut = new QSlider(Qt::Horizontal, box);
        sliderOut->setObjectName(objName);
        sliderOut->setRange(0, 100);
        sliderOut->setValue(initVal);
        QObject::connect(sliderOut, &QSlider::valueChanged, valueOut, [valueOut](int val) {
            valueOut->setText(QStringLiteral("%1%").arg(val));
        });

        v->addLayout(top);
        v->addWidget(sliderOut);
        return box;
    };

    layout->addWidget(makeLabeledSlider(
        QStringLiteral("灵敏度 / 容差"),
        QStringLiteral("layerExtractSensitivitySlider"),
        50,
        m_extractSensSlider,
        m_extractSensValueLabel));

    layout->addWidget(makeLabeledSlider(
        QStringLiteral("边缘柔和度"),
        QStringLiteral("layerExtractSoftnessSlider"),
        35,
        m_extractSoftSlider,
        m_extractSoftValueLabel));

    m_extractActionButtons.clear();

    auto makeExtractBtn = [this, page](
                              algo::LayerExtractionKind kind,
                              const char* objName,
                              const QString& accentHex = QString()) -> QPushButton* {
        auto* btn = new QPushButton(algo::layerExtractionButtonLabel(kind), page);
        btn->setObjectName(QString::fromLatin1(objName));
        btn->setFixedHeight(27);
        btn->setCursor(Qt::PointingHandCursor);
        if (!accentHex.isEmpty()) {
            btn->setStyleSheet(QStringLiteral(
                "QPushButton {"
                "  background-color: #363636; color: #E2E2E2;"
                "  border: 1px solid #4D4D4D; border-left: 3px solid %1;"
                "  border-radius: 3px; padding: 0 5px; font-size: 11px; text-align: left;"
                "}"
                "QPushButton:hover { background-color: #444444; border-color: #626262; border-left-color: %1; }"
                "QPushButton:pressed { background-color: #2E4864; }"
                "QPushButton:disabled { color: #777777; background-color: #2D2D2D; }")
                                   .arg(accentHex));
        } else {
            btn->setStyleSheet(QStringLiteral(
                "QPushButton {"
                "  background-color: #363636; color: #E2E2E2;"
                "  border: 1px solid #4D4D4D; border-radius: 3px; padding: 0 4px; font-size: 11px;"
                "}"
                "QPushButton:hover { background-color: #444444; border-color: #626262; }"
                "QPushButton:pressed { background-color: #2E4864; }"
                "QPushButton:disabled { color: #777777; background-color: #2D2D2D; }"));
        }
        connect(btn, &QPushButton::clicked, this, [this, kind]() {
            emit layerExtractRequested(currentLayerExtractParams(kind));
        });
        m_extractActionButtons.push_back(btn);
        return btn;
    };

    // 2. 影调分层（3 项）
    layout->addWidget(makeSubTitle(QStringLiteral("影调分层")));
    auto* toneGrid = new QGridLayout();
    toneGrid->setContentsMargins(0, 0, 0, 0);
    toneGrid->setHorizontalSpacing(5);
    toneGrid->setVerticalSpacing(5);
    toneGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Grayscale, "extractBtn_Grayscale", QStringLiteral("#9E9E9E")), 0, 0);
    toneGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Shadows, "extractBtn_Shadows", QStringLiteral("#4A4A4A")), 0, 1);
    toneGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Highlights, "extractBtn_Highlights", QStringLiteral("#EAEAEA")), 0, 2);
    layout->addLayout(toneGrid);

    // 3. 色彩 / 颜料分层（8 项 + 一键全部分色）
    layout->addWidget(makeSubTitle(QStringLiteral("色彩 / 颜料分层")));
    auto* colorGrid = new QGridLayout();
    colorGrid->setContentsMargins(0, 0, 0, 0);
    colorGrid->setHorizontalSpacing(6);
    colorGrid->setVerticalSpacing(5);
    colorGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Red, "extractBtn_Red", QStringLiteral("#D94A4A")), 0, 0);
    colorGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Orange, "extractBtn_Orange", QStringLiteral("#D9893B")), 0, 1);
    colorGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Yellow, "extractBtn_Yellow", QStringLiteral("#D9C54A")), 1, 0);
    colorGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Green, "extractBtn_Green", QStringLiteral("#4FA866")), 1, 1);
    colorGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Cyan, "extractBtn_Cyan", QStringLiteral("#3EA8B5")), 2, 0);
    colorGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Blue, "extractBtn_Blue", QStringLiteral("#4A7FD9")), 2, 1);
    colorGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Purple, "extractBtn_Purple", QStringLiteral("#9A63C9")), 3, 0);
    colorGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::White, "extractBtn_White", QStringLiteral("#F0F0F0")), 3, 1);
    layout->addLayout(colorGrid);

    auto* allColorsBtn = new QPushButton(QStringLiteral("一键提取全部色彩层 (8 色)"), page);
    allColorsBtn->setObjectName(QStringLiteral("extractAllColorsButton"));
    allColorsBtn->setFixedHeight(28);
    allColorsBtn->setCursor(Qt::PointingHandCursor);
    allColorsBtn->setStyleSheet(QStringLiteral(
        "QPushButton {"
        "  background-color: #365270; color: #F0F0F0;"
        "  border: 1px solid #4D749E; border-radius: 3px; font-size: 11px; font-weight: 500;"
        "}"
        "QPushButton:hover { background-color: #416386; }"
        "QPushButton:pressed { background-color: #2B425B; }"
        "QPushButton:disabled { color: #888888; background-color: #2E3740; border-color: #3E4852; }"));
    connect(allColorsBtn, &QPushButton::clicked, this, [this]() {
        emit layerExtractAllColorsRequested(currentLayerExtractParams(algo::LayerExtractionKind::Red));
    });
    m_extractActionButtons.push_back(allColorsBtn);
    layout->addWidget(allColorsBtn);

    // 4. 病害与主体分层（7 项）
    layout->addWidget(makeSubTitle(QStringLiteral("病害与主体分层")));
    auto* defectGrid = new QGridLayout();
    defectGrid->setContentsMargins(0, 0, 0, 0);
    defectGrid->setHorizontalSpacing(6);
    defectGrid->setVerticalSpacing(5);
    defectGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Creases, "extractBtn_Creases"), 0, 0);
    defectGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Missing, "extractBtn_Missing"), 0, 1);
    defectGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Cracks, "extractBtn_Cracks"), 1, 0);
    defectGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Stains, "extractBtn_Stains"), 1, 1);
    defectGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Damage, "extractBtn_Damage"), 2, 0);
    defectGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Subject, "extractBtn_Subject"), 2, 1);
    defectGrid->addWidget(makeExtractBtn(algo::LayerExtractionKind::Biological, "extractBtn_Biological"), 3, 0, 1, 2);
    layout->addLayout(defectGrid);

    m_extractStatusLabel = new QLabel(QStringLiteral("点击上方按钮自动提取并在当前组内新建图层。"), page);
    m_extractStatusLabel->setObjectName(QStringLiteral("layerExtractStatusLabel"));
    m_extractStatusLabel->setWordWrap(true);
    m_extractStatusLabel->setStyleSheet(QStringLiteral("color: #9A9A9A; font-size: 11px; background: transparent;"));
    layout->addWidget(m_extractStatusLabel);

    layout->addStretch(1);
    return page;
}

void PropertyInspectorPanel::setLayerExtractStatus(const QString& text, bool isError)
{
    if (!m_extractStatusLabel) {
        return;
    }
    m_extractStatusLabel->setText(text);
    m_extractStatusLabel->setStyleSheet(isError
                                            ? QStringLiteral("color: #E07A7A; font-size: 11px; background: transparent;")
                                            : QStringLiteral("color: #8FC49A; font-size: 11px; background: transparent;"));
}

void PropertyInspectorPanel::setLayerExtractBusy(bool busy)
{
    for (QPushButton* btn : m_extractActionButtons) {
        if (btn) {
            btn->setEnabled(!busy);
        }
    }
    if (m_extractSourceCombo) {
        m_extractSourceCombo->setEnabled(!busy);
    }
    if (m_extractSensSlider) {
        m_extractSensSlider->setEnabled(!busy);
    }
    if (m_extractSoftSlider) {
        m_extractSoftSlider->setEnabled(!busy);
    }
}

algo::LayerExtractionParams PropertyInspectorPanel::currentLayerExtractParams(algo::LayerExtractionKind kind) const
{
    algo::LayerExtractionParams params;
    params.kind = kind;
    params.source = (m_extractSourceCombo && m_extractSourceCombo->currentIndex() == 1)
        ? algo::LayerExtractionSource::ActiveLayerOnly
        : algo::LayerExtractionSource::MergedVisible;
    params.sensitivity = m_extractSensSlider ? m_extractSensSlider->value() : 50;
    params.softness = m_extractSoftSlider ? m_extractSoftSlider->value() : 35;
    params.applyPostEffects = true;
    return params;
}

QWidget* PropertyInspectorPanel::createEyedropperPage()
{
    auto* page = new QWidget(m_pages);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(12);

    layout->addWidget(createSectionTitle(QStringLiteral("吸管工具"), page));

    auto* sizeLabel = new QLabel(QStringLiteral("取样大小"), page);
    sizeLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    auto* sizeCombo = new QComboBox(page);
    sizeCombo->addItems({QStringLiteral("取样点 (1×1)"), QStringLiteral("3×3 平均"), QStringLiteral("5×5 平均"), QStringLiteral("11×11 平均")});

    auto* srcLabel = new QLabel(QStringLiteral("取样样本"), page);
    srcLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px;"));
    auto* srcCombo = new QComboBox(page);
    srcCombo->addItems({QStringLiteral("所有图层"), QStringLiteral("当前图层")});

    layout->addWidget(sizeLabel);
    layout->addWidget(sizeCombo);
    layout->addWidget(srcLabel);
    layout->addWidget(srcCombo);
    layout->addStretch(1);
    return page;
}

QWidget* PropertyInspectorPanel::createLayerPropertiesSection()
{
    auto* section = new QWidget(this);
    section->setObjectName(QStringLiteral("layerPropertiesSection"));
    section->setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QVBoxLayout(section);
    layout->setContentsMargins(10, 8, 10, 10);
    layout->setSpacing(7);

    m_layerSectionTitle = createSectionTitle(QStringLiteral("图层属性"), section);
    layout->addWidget(m_layerSectionTitle);

    m_nodeNameEdit = new QLineEdit(section);
    m_nodeNameEdit->setObjectName(QStringLiteral("nodeNameEdit"));
    m_nodeNameEdit->setPlaceholderText(QStringLiteral("名称"));
    layout->addWidget(m_nodeNameEdit);

    auto* flagsRow = new QHBoxLayout();
    flagsRow->setSpacing(10);
    m_nodeVisibleCheck = new QCheckBox(QStringLiteral("显示"), section);
    m_nodeVisibleCheck->setObjectName(QStringLiteral("nodeVisibleCheck"));
    m_nodeLockedCheck = new QCheckBox(QStringLiteral("锁定"), section);
    m_nodeLockedCheck->setObjectName(QStringLiteral("nodeLockedCheck"));
    flagsRow->addWidget(m_nodeVisibleCheck);
    flagsRow->addWidget(m_nodeLockedCheck);
    flagsRow->addStretch(1);
    layout->addLayout(flagsRow);

    m_nodeBlendCombo = new QComboBox(section);
    m_nodeBlendCombo->setObjectName(QStringLiteral("nodeBlendCombo"));
    layout->addWidget(m_nodeBlendCombo);

    auto* opTop = new QHBoxLayout();
    opTop->setContentsMargins(0, 0, 0, 0);
    auto* opLabel = new QLabel(QStringLiteral("不透明度"), section);
    opLabel->setStyleSheet(QStringLiteral("color: #CCCCCC; font-size: 12px; background: transparent;"));
    m_nodeOpacityValueLabel = new QLabel(QStringLiteral("100%"), section);
    m_nodeOpacityValueLabel->setStyleSheet(QStringLiteral("color: #9E9E9E; font-size: 12px; background: transparent;"));
    opTop->addWidget(opLabel);
    opTop->addStretch(1);
    opTop->addWidget(m_nodeOpacityValueLabel);
    layout->addLayout(opTop);

    m_nodeOpacitySlider = new QSlider(Qt::Horizontal, section);
    m_nodeOpacitySlider->setObjectName(QStringLiteral("nodeOpacitySlider"));
    m_nodeOpacitySlider->setRange(0, 100);
    m_nodeOpacitySlider->setValue(100);
    layout->addWidget(m_nodeOpacitySlider);

    auto* orderRow = new QHBoxLayout();
    orderRow->setSpacing(4);
    m_moveUpBtn = new QPushButton(QStringLiteral("上移"), section);
    m_moveUpBtn->setObjectName(QStringLiteral("nodeMoveUpButton"));
    m_moveUpBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_moveUpBtn->setCursor(Qt::PointingHandCursor);

    m_moveDownBtn = new QPushButton(QStringLiteral("下移"), section);
    m_moveDownBtn->setObjectName(QStringLiteral("nodeMoveDownButton"));
    m_moveDownBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_moveDownBtn->setCursor(Qt::PointingHandCursor);

    m_mergeBtn = new QPushButton(QStringLiteral("向下合并"), section);
    m_mergeBtn->setObjectName(QStringLiteral("nodeMergeButton"));
    m_mergeBtn->setProperty("role", QStringLiteral("inspectorSecondary"));
    m_mergeBtn->setCursor(Qt::PointingHandCursor);

    orderRow->addWidget(m_moveUpBtn, 1);
    orderRow->addWidget(m_moveDownBtn, 1);
    orderRow->addWidget(m_mergeBtn, 1);
    layout->addLayout(orderRow);

    connect(m_nodeNameEdit, &QLineEdit::editingFinished, this, [this]() {
        if (m_syncingNode || !m_document) {
            return;
        }
        if (auto node = m_document->activeTargetNode()) {
            m_document->renameNode(node->id(), m_nodeNameEdit->text());
        }
    });

    connect(m_nodeVisibleCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_syncingNode || !m_document) {
            return;
        }
        if (auto node = m_document->activeTargetNode()) {
            m_document->setNodeVisible(node->id(), checked);
        }
    });

    connect(m_nodeLockedCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_syncingNode || !m_document) {
            return;
        }
        if (auto node = m_document->activeTargetNode()) {
            m_document->setNodeLocked(node->id(), checked);
        }
    });

    connect(m_nodeBlendCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (m_syncingNode || !m_document || idx < 0) {
            return;
        }
        auto node = m_document->activeTargetNode();
        if (!node) {
            return;
        }
        if (node->type() == doc::LayerType::Group) {
            if (idx < static_cast<int>(std::size(kGroupBlendEntries))) {
                const auto& e = kGroupBlendEntries[idx];
                m_document->setNodeBlendMode(node->id(), e.mode, e.isPassThrough);
            }
        } else {
            if (idx < static_cast<int>(std::size(kLayerBlendEntries))) {
                const auto& e = kLayerBlendEntries[idx];
                m_document->setNodeBlendMode(node->id(), e.mode, false);
            }
        }
    });

    connect(m_nodeOpacitySlider, &QSlider::valueChanged, this, [this](int val) {
        m_nodeOpacityValueLabel->setText(QStringLiteral("%1%").arg(val));
        if (m_syncingNode || !m_document) {
            return;
        }
        if (auto node = m_document->activeTargetNode()) {
            m_document->setNodeOpacity(node->id(), static_cast<float>(val) / 100.0f);
        }
    });

    connect(m_moveUpBtn, &QPushButton::clicked, this, [this]() {
        if (!m_document) {
            return;
        }
        if (m_document->activeLayer()) {
            m_document->moveActiveLayerOrder(+1);
        } else {
            m_document->moveActiveGroupOrder(+1);
        }
    });

    connect(m_moveDownBtn, &QPushButton::clicked, this, [this]() {
        if (!m_document) {
            return;
        }
        if (m_document->activeLayer()) {
            m_document->moveActiveLayerOrder(-1);
        } else {
            m_document->moveActiveGroupOrder(-1);
        }
    });

    connect(m_mergeBtn, &QPushButton::clicked, this, [this]() {
        if (!m_document) {
            return;
        }
        if (m_document->activeLayer()) {
            m_document->mergeActiveLayerDown();
        } else {
            m_document->mergeActiveGroup();
        }
    });

    return section;
}

void PropertyInspectorPanel::syncMoveFieldsFromToolAndDoc()
{
    if (!m_moveAutoSelectCheck) {
        return;
    }
    m_syncingMove = true;
    if (m_moveTool) {
        m_moveAutoSelectCheck->setChecked(m_moveTool->autoSelect());
        m_moveAutoSelectTargetCombo->setCurrentIndex(static_cast<int>(m_moveTool->autoSelectTarget()));
        m_moveAutoSelectTargetCombo->setEnabled(m_moveTool->autoSelect());
        m_moveShowBoundsCheck->setChecked(m_moveTool->showTransformControls());
        m_moveSnapGuidesCheck->setChecked(m_moveTool->snapGuides());
    }

    auto node = m_document ? m_document->activeTargetNode() : nullptr;
    const bool movable = node && m_document->canMoveNode(node->id());
    m_moveOffsetXSpin->setEnabled(movable);
    m_moveOffsetYSpin->setEnabled(movable);
    if (node) {
        m_moveOffsetXSpin->setValue(node->offset().x());
        m_moveOffsetYSpin->setValue(node->offset().y());
    } else {
        m_moveOffsetXSpin->setValue(0);
        m_moveOffsetYSpin->setValue(0);
    }
    for (int i = 0; i < 6; ++i) {
        if (m_moveAlignBtns[i]) {
            m_moveAlignBtns[i]->setEnabled(movable);
        }
    }
    m_syncingMove = false;
}

void PropertyInspectorPanel::syncCropFieldsFromTool()
{
    if (!m_cropTool || !m_cropXSpin) {
        return;
    }
    m_syncingCrop = true;
    const QRect r = m_cropTool->cropRect();
    m_cropXSpin->setValue(r.left());
    m_cropYSpin->setValue(r.top());
    m_cropWSpin->setValue(r.width());
    m_cropHSpin->setValue(r.height());
    m_cropAspectCombo->setCurrentIndex(static_cast<int>(m_cropTool->aspectMode()));
    m_cropDeletePixelsCheck->setChecked(m_cropTool->deleteCroppedPixels());
    m_cropThirdsCheck->setChecked(m_cropTool->showRuleOfThirds());
    m_syncingCrop = false;
}

void PropertyInspectorPanel::syncLassoFieldsFromTool()
{
    if (!m_lassoTool || !m_lassoModeCombo) {
        return;
    }
    m_syncingLasso = true;
    m_lassoModeCombo->setCurrentIndex(static_cast<int>(m_lassoTool->mode()));
    m_lassoCombineCombo->setCurrentIndex(static_cast<int>(m_lassoTool->combineMode()));
    m_lassoFeatherSlider->setValue(m_lassoTool->featherRadius());
    m_lassoFeatherValueLabel->setText(QStringLiteral("%1 px").arg(m_lassoTool->featherRadius()));
    m_lassoAntiAliasCheck->setChecked(m_lassoTool->antiAlias());
    m_syncingLasso = false;
}

void PropertyInspectorPanel::syncCloneStampFieldsFromTool()
{
    if (!m_cloneStampTool || !m_cloneSizeSlider) {
        return;
    }
    m_syncingClone = true;
    m_cloneSizeSlider->setValue(m_cloneStampTool->diameter());
    m_cloneSizeValueLabel->setText(QStringLiteral("%1 px").arg(m_cloneStampTool->diameter()));
    m_cloneHardnessSlider->setValue(m_cloneStampTool->hardness());
    m_cloneHardnessValueLabel->setText(QStringLiteral("%1%").arg(m_cloneStampTool->hardness()));
    m_cloneOpacitySlider->setValue(m_cloneStampTool->opacity());
    m_cloneOpacityValueLabel->setText(QStringLiteral("%1%").arg(m_cloneStampTool->opacity()));
    m_cloneFlowSlider->setValue(m_cloneStampTool->flow());
    m_cloneFlowValueLabel->setText(QStringLiteral("%1%").arg(m_cloneStampTool->flow()));
    m_cloneSpacingSlider->setValue(m_cloneStampTool->spacing());
    m_cloneSpacingValueLabel->setText(QStringLiteral("%1%").arg(m_cloneStampTool->spacing()));
    m_cloneAlignedCheck->setChecked(m_cloneStampTool->aligned());
    m_cloneShowOverlayCheck->setChecked(m_cloneStampTool->showSourceOverlay());
    m_cloneSampleScopeCombo->setCurrentIndex(static_cast<int>(m_cloneStampTool->sampleScope()));

    int blendIdx = 0;
    for (int i = 0; i < static_cast<int>(std::size(kLayerBlendEntries)); ++i) {
        if (kLayerBlendEntries[i].mode == m_cloneStampTool->blendMode()) {
            blendIdx = i;
            break;
        }
    }
    m_cloneBlendModeCombo->setCurrentIndex(blendIdx);
    m_syncingClone = false;
}

void PropertyInspectorPanel::syncSpotHealingFieldsFromTool()
{
    if (!m_spotHealingTool || !m_healingSizeSlider) {
        return;
    }
    m_syncingHealing = true;
    m_healingSizeSlider->setValue(m_spotHealingTool->diameter());
    m_healingSizeValueLabel->setText(QStringLiteral("%1 px").arg(m_spotHealingTool->diameter()));
    m_healingHardnessSlider->setValue(m_spotHealingTool->hardness());
    m_healingHardnessValueLabel->setText(QStringLiteral("%1%").arg(m_spotHealingTool->hardness()));
    m_healingOpacitySlider->setValue(m_spotHealingTool->opacity());
    m_healingOpacityValueLabel->setText(QStringLiteral("%1%").arg(m_spotHealingTool->opacity()));
    m_healingSpacingSlider->setValue(m_spotHealingTool->spacing());
    m_healingSpacingValueLabel->setText(QStringLiteral("%1%").arg(m_spotHealingTool->spacing()));
    m_healingModeCombo->setCurrentIndex(static_cast<int>(m_spotHealingTool->healingMode()));
    m_healingSampleAllLayersCheck->setChecked(m_spotHealingTool->sampleAllLayers());

    int blendIdx = 0;
    for (int i = 0; i < static_cast<int>(std::size(kLayerBlendEntries)); ++i) {
        if (kLayerBlendEntries[i].mode == m_spotHealingTool->blendMode()) {
            blendIdx = i;
            break;
        }
    }
    m_healingBlendModeCombo->setCurrentIndex(blendIdx);
    m_syncingHealing = false;
}

void PropertyInspectorPanel::syncAiRestoreFieldsFromTool()
{
    if (!m_aiRestoreTool || !m_aiBrushSizeSlider) {
        return;
    }
    m_syncingAi = true;
    const AiRestoreSelectionMode selMode = m_aiRestoreTool->selectionMode();
    const bool isBox = (selMode == AiRestoreSelectionMode::Box);
    const bool isBrush = (selMode == AiRestoreSelectionMode::Brush);
    const bool isEraseResult = (selMode == AiRestoreSelectionMode::EraseResult);
    if (m_aiBoxModeBtn) {
        m_aiBoxModeBtn->setChecked(isBox);
    }
    m_aiPaintModeBtn->setChecked(isBrush && !m_aiRestoreTool->eraseMode());
    m_aiEraseModeBtn->setChecked(isBrush && m_aiRestoreTool->eraseMode());
    if (m_aiBrushControlsWidget) {
        m_aiBrushControlsWidget->setVisible(isBrush || isEraseResult);
    }
    m_aiBrushSizeSlider->setValue(m_aiRestoreTool->diameter());
    m_aiBrushSizeValueLabel->setText(QStringLiteral("%1 px").arg(m_aiRestoreTool->diameter()));

    if (m_aiIntentCombo) {
        m_aiIntentCombo->setCurrentIndex(static_cast<int>(m_aiRestoreTool->restoreIntent()));
    }
    if (m_aiPromptEdit && m_aiPromptEdit->toPlainText() != m_aiRestoreTool->customPrompt()) {
        m_aiPromptEdit->setPlainText(m_aiRestoreTool->customPrompt());
    }
    m_aiOutputModeCombo->setCurrentIndex(m_aiRestoreTool->outputToNewLayer() ? 0 : 1);
    m_aiSeamlessColorCheck->setChecked(m_aiRestoreTool->seamlessColorMatch());

    if (m_aiFeatherSlider && m_aiFeatherValueLabel) {
        const int f = m_aiRestoreTool->featherRadius();
        m_aiFeatherSlider->setValue(f);
        m_aiFeatherValueLabel->setText(f == 0 ? QStringLiteral("自动") : QStringLiteral("%1 px").arg(f));
    }
    if (m_aiOpacitySlider && m_aiOpacityValueLabel) {
        const int op = m_aiRestoreTool->opacity();
        m_aiOpacitySlider->setValue(op);
        m_aiOpacityValueLabel->setText(QStringLiteral("%1%").arg(op));
    }

    const bool hasActiveMask = m_aiRestoreTool->hasMask();
    const bool hasResultLayer = m_aiRestoreTool->hasResultLayer();
    m_aiClearMaskBtn->setEnabled(!m_aiBusy && hasActiveMask);
    if (m_aiRestoreLastBtn) {
        m_aiRestoreLastBtn->setEnabled(!m_aiBusy && m_aiRestoreTool->hasLastMask());
    }
    if (m_aiAnalyzePromptBtn) {
        m_aiAnalyzePromptBtn->setEnabled(!m_aiBusy && hasActiveMask);
    }
    if (m_aiCompareBtn) {
        m_aiCompareBtn->setEnabled(!m_aiBusy && hasResultLayer);
    }
    if (m_aiEraseResultBtn) {
        m_aiEraseResultBtn->setEnabled(!m_aiBusy && hasResultLayer);
        m_aiEraseResultBtn->setChecked(isEraseResult && hasResultLayer);
    }
    m_aiLoadSelBtn->setEnabled(!m_aiBusy && m_document && !m_document->selection()->isEmpty());
    m_syncingAi = false;
}

void PropertyInspectorPanel::syncAiMattingFieldsFromTool()
{
    if (!m_aiMattingTool || !m_mattingPromptModeBtn) {
        return;
    }
    m_syncingMatting = true;
    const AiMattingInteractionMode mode = m_aiMattingTool->interactionMode();
    const bool hasPrompts = m_aiMattingTool->hasPrompts();
    const bool hasMatte = m_aiMattingTool->hasPreviewMatte();
    const bool hasManual = m_aiMattingTool->hasManualBrushEdits();

    m_mattingPromptModeBtn->setChecked(mode == AiMattingInteractionMode::Prompt);
    m_mattingKeepBrushBtn->setChecked(mode == AiMattingInteractionMode::KeepBrush);
    m_mattingEraseBrushBtn->setChecked(mode == AiMattingInteractionMode::EraseBrush);
    m_mattingKeepBrushBtn->setEnabled(!m_mattingBusy && hasMatte);
    m_mattingEraseBrushBtn->setEnabled(!m_mattingBusy && hasMatte);

    if (m_mattingBrushWidget) {
        m_mattingBrushWidget->setVisible(
            mode == AiMattingInteractionMode::KeepBrush || mode == AiMattingInteractionMode::EraseBrush);
    }
    if (m_mattingBrushSizeSlider && m_mattingBrushSizeValueLabel) {
        m_mattingBrushSizeSlider->setValue(m_aiMattingTool->brushDiameter());
        m_mattingBrushSizeValueLabel->setText(QStringLiteral("%1 px").arg(m_aiMattingTool->brushDiameter()));
    }
    if (m_mattingClearBrushBtn) {
        m_mattingClearBrushBtn->setEnabled(!m_mattingBusy && hasManual);
    }
    if (m_mattingUndoPromptBtn) {
        m_mattingUndoPromptBtn->setEnabled(!m_mattingBusy && hasPrompts);
    }
    if (m_mattingResetBtn) {
        m_mattingResetBtn->setEnabled(!m_mattingBusy && (hasPrompts || hasMatte));
    }
    if (m_mattingCompareBtn) {
        m_mattingCompareBtn->setEnabled(!m_mattingBusy && hasMatte);
    }
    if (m_mattingPreviewModeCombo) {
        m_mattingPreviewModeCombo->setCurrentIndex(static_cast<int>(m_aiMattingTool->previewMode()));
    }
    if (m_mattingVariantCombo) {
        m_mattingVariantCombo->setCurrentIndex(std::clamp(m_aiMattingTool->refineParams().maskVariant + 1, 0, 4));
    }
    if (m_mattingEdgeRefineSlider && m_mattingEdgeRefineValueLabel) {
        const int v = m_aiMattingTool->refineParams().edgeRefineStrength;
        m_mattingEdgeRefineSlider->setValue(v);
        m_mattingEdgeRefineValueLabel->setText(QStringLiteral("%1%").arg(v));
    }
    if (m_mattingExpandSlider && m_mattingExpandValueLabel) {
        const int v = m_aiMattingTool->refineParams().expandShrinkPx;
        m_mattingExpandSlider->setValue(v);
        m_mattingExpandValueLabel->setText(v > 0 ? QStringLiteral("+%1 px").arg(v) : QStringLiteral("%1 px").arg(v));
    }
    if (m_mattingFeatherSlider && m_mattingFeatherValueLabel) {
        const int v = m_aiMattingTool->refineParams().featherRadiusPx;
        m_mattingFeatherSlider->setValue(v);
        m_mattingFeatherValueLabel->setText(QStringLiteral("%1 px").arg(v));
    }
    if (m_mattingDecontaminateCheck) {
        m_mattingDecontaminateCheck->setChecked(m_aiMattingTool->refineParams().decontaminateEdges);
    }
    if (m_mattingOutputModeCombo) {
        m_mattingOutputModeCombo->setCurrentIndex(static_cast<int>(m_aiMattingTool->outputMode()));
    }
    if (m_mattingApplyBtn) {
        m_mattingApplyBtn->setEnabled(!m_mattingBusy && hasMatte);
    }
    m_syncingMatting = false;
}

void PropertyInspectorPanel::syncHdRestoreFieldsFromTool()
{
    if (!m_hdRestoreTool || !m_hdModeCombo) {
        return;
    }
    m_syncingHd = true;
    m_hdModeCombo->setCurrentIndex(static_cast<int>(m_hdRestoreTool->hdMode()));
    m_hdScopeCombo->setCurrentIndex(static_cast<int>(m_hdRestoreTool->scope()));
    m_hdResolutionCombo->setCurrentIndex(static_cast<int>(m_hdRestoreTool->resolutionPreset()));

    const bool allowCanvasUpscale = (m_hdRestoreTool->scope() == ai::HdRestoreScope::FullImage)
        && (m_hdRestoreTool->resolutionPreset() != ai::HdRestoreResolutionPreset::Original);
    m_hdUpscaleCanvasCheck->setEnabled(allowCanvasUpscale);
    m_hdUpscaleCanvasCheck->setChecked(m_hdRestoreTool->upscaleCanvasWhenHigher());

    m_hdUseVlCheck->setChecked(m_hdRestoreTool->useVlAnalyze());
    if (m_hdPromptEdit->toPlainText() != m_hdRestoreTool->customPrompt()) {
        m_hdPromptEdit->setPlainText(m_hdRestoreTool->customPrompt());
    }
    m_hdPreserveToneCheck->setChecked(m_hdRestoreTool->preserveTone());
    m_hdStrengthSlider->setValue(m_hdRestoreTool->strength());
    m_hdStrengthValueLabel->setText(QStringLiteral("%1%").arg(m_hdRestoreTool->strength()));

    const bool hasResult = m_hdRestoreTool->hasResultLayer();
    const bool isErase = (m_hdRestoreTool->interactionMode() == HdRestoreInteractionMode::EraseResult);
    m_hdCurtainBtn->setEnabled(!m_hdBusy && hasResult);
    m_hdCurtainBtn->setChecked(hasResult && m_hdRestoreTool->isCurtainEnabled());
    m_hdCompareBtn->setEnabled(!m_hdBusy && hasResult);
    m_hdEraseResultBtn->setEnabled(!m_hdBusy && hasResult);
    m_hdEraseResultBtn->setChecked(hasResult && isErase);
    m_hdBrushWidget->setVisible(hasResult && isErase);
    m_hdBrushSizeSlider->setValue(m_hdRestoreTool->eraseBrushDiameter());
    m_hdBrushSizeValueLabel->setText(QStringLiteral("%1 px").arg(m_hdRestoreTool->eraseBrushDiameter()));

    m_syncingHd = false;
}

void PropertyInspectorPanel::syncAutoColorButtons()
{
    if (!m_autoRefImgBtn) {
        return;
    }
    const bool hasImg = m_autoHasImage;
    const bool hasLut = m_autoHasLut;
    const bool canBake = hasLut && m_document && m_document->canPaintOnActiveLayer();

    m_autoRefImgBtn->setEnabled(hasImg);
    m_autoPreviewCheck->setEnabled(hasLut);
    m_autoStrengthSlider->setEnabled(hasLut);
    m_autoBakeBtn->setEnabled(canBake);
    m_autoClearBtn->setEnabled(hasLut);
}

void PropertyInspectorPanel::refreshAutoColorPatchEditor()
{
    if (!m_autoPatchDetailBox) {
        return;
    }
    if (!m_autoResult.has_value() || !m_autoResult->success
        || m_autoSelectedPatch < 0 || m_autoSelectedPatch >= 24) {
        m_autoPatchDetailBox->setVisible(false);
        return;
    }

    const std::size_t idx = static_cast<std::size_t>(m_autoSelectedPatch);
    const auto& spec = algo::colorCardReferenceSpecs(m_autoOptions.standard)[idx];
    const auto& sample = m_autoResult->patches[idx];
    const algo::Rgb8 refRgb = spec.refSrgb;
    const algo::Rgb8 corRgb = sample.correctedRgb;

    auto formatHex = [](algo::Rgb8 c) {
        return QStringLiteral("#%1%2%3")
            .arg(c.r, 2, 16, QLatin1Char('0'))
            .arg(c.g, 2, 16, QLatin1Char('0'))
            .arg(c.b, 2, 16, QLatin1Char('0'))
            .toUpper();
    };

    m_syncingAutoColor = true;
    m_autoPatchDetailBox->setVisible(true);
    m_autoPatchTitleLabel->setText(QStringLiteral("#%1 %2 %3").arg(spec.index).arg(spec.code, spec.nameZh));
    m_autoPatchDeltaELabel->setText(QStringLiteral("ΔE %1").arg(sample.deltaEAfter, 0, 'f', 2));
    const QString deColor = sample.saturated
        ? QStringLiteral("#FF8A3D")
        : (sample.deltaEAfter <= 2.0 ? QStringLiteral("#4CD97B")
                                     : (sample.deltaEAfter <= 4.0 ? QStringLiteral("#FFC44D")
                                                                  : QStringLiteral("#FF6B6B")));
    m_autoPatchDeltaELabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; font-weight: 600; background: transparent;").arg(deColor));

    const QString refHex = formatHex(refRgb);
    const QString corHex = formatHex(corRgb);
    m_autoPatchRefSwatch->setStyleSheet(
        QStringLiteral("background-color: %1; border: 1px solid #4A4A4A; border-radius: 3px;").arg(refHex));
    m_autoPatchRefHex->setText(refHex);
    m_autoPatchCorSwatch->setStyleSheet(
        QStringLiteral("background-color: %1; border: 1px solid #4A4A4A; border-radius: 3px;").arg(corHex));
    m_autoPatchCorHex->setText(corHex);

    auto configureRow = [&](int row, bool visible, const QString& chName, int refVal, int curVal, int maxV, const QString& suffix) {
        m_autoPatchRowWidgets[row]->setVisible(visible);
        if (!visible) {
            return;
        }
        m_autoPatchRowLabels[row]->setText(QStringLiteral("%1 (标准 %2%3)").arg(chName).arg(refVal).arg(suffix));
        m_autoPatchRowValues[row]->setText(QStringLiteral("%1%2").arg(curVal).arg(suffix));
        m_autoPatchRowSliders[row]->setRange(0, maxV);
        m_autoPatchRowSliders[row]->setValue(std::clamp(curVal, 0, maxV));
    };

    if (m_autoPatchColorSpace == 0) {
        // RGB
        configureRow(0, true, QStringLiteral("R"), refRgb.r, corRgb.r, 255, QString());
        configureRow(1, true, QStringLiteral("G"), refRgb.g, corRgb.g, 255, QString());
        configureRow(2, true, QStringLiteral("B"), refRgb.b, corRgb.b, 255, QString());
        configureRow(3, false, QString(), 0, 0, 100, QString());
    } else if (m_autoPatchColorSpace == 1) {
        // HSB
        const algo::HsbColor refHsb = algo::rgbToHsb(refRgb);
        const algo::HsbColor corHsb = algo::rgbToHsb(corRgb);
        configureRow(0, true, QStringLiteral("H"), static_cast<int>(std::lround(refHsb.h)) % 360, static_cast<int>(std::lround(corHsb.h)) % 360, 359, QStringLiteral("°"));
        configureRow(1, true, QStringLiteral("S"), static_cast<int>(std::lround(refHsb.s)), static_cast<int>(std::lround(corHsb.s)), 100, QStringLiteral("%"));
        configureRow(2, true, QStringLiteral("B"), static_cast<int>(std::lround(refHsb.b)), static_cast<int>(std::lround(corHsb.b)), 100, QStringLiteral("%"));
        configureRow(3, false, QString(), 0, 0, 100, QString());
    } else {
        // CMYK
        const algo::CmykColor refCmyk = algo::rgbToCmyk(refRgb);
        const algo::CmykColor corCmyk = algo::rgbToCmyk(corRgb);
        configureRow(0, true, QStringLiteral("C"), static_cast<int>(std::lround(refCmyk.c)), static_cast<int>(std::lround(corCmyk.c)), 100, QStringLiteral("%"));
        configureRow(1, true, QStringLiteral("M"), static_cast<int>(std::lround(refCmyk.m)), static_cast<int>(std::lround(corCmyk.m)), 100, QStringLiteral("%"));
        configureRow(2, true, QStringLiteral("Y"), static_cast<int>(std::lround(refCmyk.y)), static_cast<int>(std::lround(corCmyk.y)), 100, QStringLiteral("%"));
        configureRow(3, true, QStringLiteral("K"), static_cast<int>(std::lround(refCmyk.k)), static_cast<int>(std::lround(corCmyk.k)), 100, QStringLiteral("%"));
    }
    m_syncingAutoColor = false;
}

void PropertyInspectorPanel::emitAutoColorPatchSliderEdit(bool commit)
{
    if (m_autoSelectedPatch < 0 || m_autoSelectedPatch >= 24) {
        return;
    }
    algo::Rgb8 nextRgb{};
    if (m_autoPatchColorSpace == 0) {
        nextRgb = algo::Rgb8{
            static_cast<std::uint8_t>(std::clamp(m_autoPatchRowSliders[0]->value(), 0, 255)),
            static_cast<std::uint8_t>(std::clamp(m_autoPatchRowSliders[1]->value(), 0, 255)),
            static_cast<std::uint8_t>(std::clamp(m_autoPatchRowSliders[2]->value(), 0, 255)),
        };
        m_autoPatchRowValues[0]->setText(QString::number(nextRgb.r));
        m_autoPatchRowValues[1]->setText(QString::number(nextRgb.g));
        m_autoPatchRowValues[2]->setText(QString::number(nextRgb.b));
    } else if (m_autoPatchColorSpace == 1) {
        const algo::HsbColor hsb{
            static_cast<double>(m_autoPatchRowSliders[0]->value()),
            static_cast<double>(m_autoPatchRowSliders[1]->value()),
            static_cast<double>(m_autoPatchRowSliders[2]->value()),
        };
        m_autoPatchRowValues[0]->setText(QStringLiteral("%1°").arg(m_autoPatchRowSliders[0]->value()));
        m_autoPatchRowValues[1]->setText(QStringLiteral("%1%").arg(m_autoPatchRowSliders[1]->value()));
        m_autoPatchRowValues[2]->setText(QStringLiteral("%1%").arg(m_autoPatchRowSliders[2]->value()));
        nextRgb = algo::hsbToRgb(hsb);
    } else {
        const algo::CmykColor cmyk{
            static_cast<double>(m_autoPatchRowSliders[0]->value()),
            static_cast<double>(m_autoPatchRowSliders[1]->value()),
            static_cast<double>(m_autoPatchRowSliders[2]->value()),
            static_cast<double>(m_autoPatchRowSliders[3]->value()),
        };
        for (int r = 0; r < 4; ++r) {
            m_autoPatchRowValues[r]->setText(QStringLiteral("%1%").arg(m_autoPatchRowSliders[r]->value()));
        }
        nextRgb = algo::cmykToRgb(cmyk);
    }
    emit autoColorPatchColorChanged(m_autoSelectedPatch, nextRgb, commit);
}

void PropertyInspectorPanel::syncSelectionActionStates()
{
    if (!m_lassoDeselectBtn || !m_lassoClearPixelsBtn) {
        return;
    }
    const bool hasDoc = (m_document != nullptr);
    const bool hasSelection = hasDoc && !m_document->selection()->isEmpty();
    const auto activeLayer = hasDoc ? m_document->activeLayer() : nullptr;
    const bool hasRasterContent = activeLayer
        && activeLayer->type() == doc::LayerType::Raster
        && activeLayer->hasVisualContent();
    const bool canTransformPixels = hasDoc && m_document->canStartFreeTransform();

    const LassoTransformMode tfMode = m_lassoTool ? m_lassoTool->transformMode() : LassoTransformMode::None;
    const bool isTransforming = (tfMode != LassoTransformMode::None);

    m_lassoCopyLayerBtn->setEnabled(!isTransforming && hasSelection && hasRasterContent);
    m_lassoCutLayerBtn->setEnabled(!isTransforming && hasSelection && canTransformPixels);

    m_lassoSelFreeTransformBtn->setChecked(tfMode == LassoTransformMode::SelectionFreeTransform);
    m_lassoSelFreeTransformBtn->setEnabled((!isTransforming && hasSelection) || tfMode == LassoTransformMode::SelectionFreeTransform);

    m_lassoDistortBtn->setChecked(tfMode == LassoTransformMode::SelectionDistort);
    m_lassoDistortBtn->setEnabled((!isTransforming && hasSelection) || tfMode == LassoTransformMode::SelectionDistort);

    m_lassoFreeTransformBtn->setChecked(tfMode == LassoTransformMode::FreeTransform);
    m_lassoFreeTransformBtn->setEnabled((!isTransforming && canTransformPixels) || tfMode == LassoTransformMode::FreeTransform);

    if (m_lassoTransformBar) {
        m_lassoTransformBar->setVisible(isTransforming);
        if (tfMode == LassoTransformMode::SelectionFreeTransform) {
            m_lassoTransformStatusLabel->setText(QStringLiteral("变换选区 · 自由变换（仅选区）"));
        } else if (tfMode == LassoTransformMode::SelectionDistort) {
            m_lassoTransformStatusLabel->setText(QStringLiteral("变换选区 · 扭曲（仅选区）"));
        } else if (tfMode == LassoTransformMode::FreeTransform) {
            m_lassoTransformStatusLabel->setText(QStringLiteral("自由变换像素 (Ctrl+T)"));
        }
        if (isTransforming && m_scrollArea) {
            m_scrollArea->ensureWidgetVisible(m_lassoTransformBar, 0, 12);
        }
    }

    m_lassoSelectAllBtn->setEnabled(!isTransforming && hasDoc);
    m_lassoInvertBtn->setEnabled(!isTransforming && hasDoc);
    m_lassoDeselectBtn->setEnabled(!isTransforming && hasSelection);
    if (m_lassoColorRangeBtn) {
        m_lassoColorRangeBtn->setEnabled(!isTransforming && hasDoc);
    }
    m_lassoClearPixelsBtn->setEnabled(!isTransforming && hasSelection && canTransformPixels);
    if (m_aiLoadSelBtn) {
        m_aiLoadSelBtn->setEnabled(!m_aiBusy && hasSelection);
    }
}

void PropertyInspectorPanel::syncLayerPropertiesFromDocument()
{
    if (!m_layerSection) {
        return;
    }
    auto node = m_document ? m_document->activeTargetNode() : nullptr;
    m_layerSection->setEnabled(node != nullptr);
    if (!node) {
        return;
    }

    m_syncingNode = true;
    const bool isGroup = (node->type() == doc::LayerType::Group);
    m_layerSectionTitle->setText(isGroup ? QStringLiteral("组属性 (PS 逻辑)") : QStringLiteral("图层属性"));
    m_mergeBtn->setText(isGroup ? QStringLiteral("合并组") : QStringLiteral("向下合并"));

    m_nodeNameEdit->setText(node->name());
    m_nodeVisibleCheck->setChecked(node->isVisible());
    m_nodeLockedCheck->setChecked(node->isLocked());

    const int pct = static_cast<int>(std::lround(node->opacity() * 100.0f));
    m_nodeOpacitySlider->setValue(pct);
    m_nodeOpacityValueLabel->setText(QStringLiteral("%1%").arg(pct));

    m_nodeBlendCombo->clear();
    int matchIdx = 0;
    if (isGroup) {
        const bool passThrough = static_cast<const doc::GroupLayer*>(node.get())->isPassThrough();
        for (int i = 0; i < static_cast<int>(std::size(kGroupBlendEntries)); ++i) {
            m_nodeBlendCombo->addItem(QString::fromUtf8(kGroupBlendEntries[i].label));
            if (kGroupBlendEntries[i].isPassThrough == passThrough
                && (passThrough || kGroupBlendEntries[i].mode == node->blendMode())) {
                matchIdx = i;
            }
        }
    } else {
        for (int i = 0; i < static_cast<int>(std::size(kLayerBlendEntries)); ++i) {
            m_nodeBlendCombo->addItem(QString::fromUtf8(kLayerBlendEntries[i].label));
            if (kLayerBlendEntries[i].mode == node->blendMode()) {
                matchIdx = i;
            }
        }
    }
    m_nodeBlendCombo->setCurrentIndex(matchIdx);
    m_syncingNode = false;
}

void PropertyInspectorPanel::setColorGradingStack(const algo::ColorGradingStack& stack, const QString& preferredSelectId)
{
    if (m_cgStack == stack && preferredSelectId.isEmpty()) {
        syncColorGradingActionStates();
        return;
    }

    m_cgStack = stack;
    if (!preferredSelectId.isEmpty()) {
        m_cgSelectedLayerId = preferredSelectId;
    }

    if (m_cgPreviewCheck) {
        const QSignalBlocker b(m_cgPreviewCheck);
        m_cgPreviewCheck->setChecked(m_cgStack.previewEnabled);
    }

    rebuildColorGradingLayerList();
    syncColorGradingEditorFromSelection();
    syncColorGradingActionStates();
}

void PropertyInspectorPanel::setColorGradingHasImage(bool hasImage)
{
    m_cgHasImage = hasImage;
    syncColorGradingActionStates();
}

void PropertyInspectorPanel::setColorGradingHistogram(const std::array<int, 256>& histogram)
{
    if (m_cgCurveEditor) {
        m_cgCurveEditor->setHistogram(histogram);
    }
}

algo::ColorGradingLayer* PropertyInspectorPanel::findSelectedColorGradingLayer()
{
    for (auto& layer : m_cgStack.layers) {
        if (layer.id == m_cgSelectedLayerId) {
            return &layer;
        }
    }
    return nullptr;
}

const algo::ColorGradingLayer* PropertyInspectorPanel::findSelectedColorGradingLayer() const
{
    for (const auto& layer : m_cgStack.layers) {
        if (layer.id == m_cgSelectedLayerId) {
            return &layer;
        }
    }
    return nullptr;
}

void PropertyInspectorPanel::rebuildColorGradingLayerList()
{
    if (!m_cgLayerList) {
        return;
    }
    m_syncingColorGrading = true;
    m_cgLayerList->clear();

    // PS 习惯：列表顶部 = 栈顶（最后求值），列表底部 = 栈底（最先求值）
    int selectedRow = -1;
    for (int i = static_cast<int>(m_cgStack.layers.size()) - 1; i >= 0; --i) {
        const auto& layer = m_cgStack.layers[static_cast<std::size_t>(i)];
        const QString display = layer.isIdentity()
            ? layer.name
            : (layer.name + QStringLiteral("  ●"));
        auto* item = new QListWidgetItem(display, m_cgLayerList);
        item->setData(Qt::UserRole, layer.id);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        item->setCheckState(layer.enabled ? Qt::Checked : Qt::Unchecked);
        if (layer.id == m_cgSelectedLayerId) {
            selectedRow = m_cgLayerList->count() - 1;
        }
    }

    if (selectedRow < 0 && m_cgLayerList->count() > 0) {
        selectedRow = 0;
        m_cgSelectedLayerId = m_cgLayerList->item(0)->data(Qt::UserRole).toString();
    } else if (m_cgLayerList->count() == 0) {
        m_cgSelectedLayerId.clear();
    }

    if (selectedRow >= 0) {
        m_cgLayerList->setCurrentRow(selectedRow);
    }
    m_syncingColorGrading = false;
}

void PropertyInspectorPanel::updateSelectedColorGradingListItemText()
{
    if (!m_cgLayerList || m_cgSelectedLayerId.isEmpty()) {
        return;
    }
    const auto* layer = findSelectedColorGradingLayer();
    if (!layer) {
        return;
    }
    m_syncingColorGrading = true;
    for (int r = 0; r < m_cgLayerList->count(); ++r) {
        QListWidgetItem* item = m_cgLayerList->item(r);
        if (item && item->data(Qt::UserRole).toString() == layer->id) {
            item->setText(layer->isIdentity() ? layer->name : (layer->name + QStringLiteral("  ●")));
            break;
        }
    }
    m_syncingColorGrading = false;
}

void PropertyInspectorPanel::switchColorGradingEditorPage(int pageIdx)
{
    if (!m_cgEditorStack || pageIdx < 0 || pageIdx >= m_cgEditorStack->count()) {
        return;
    }
    m_cgEditorStack->setCurrentIndex(pageIdx);
    for (int i = 0; i < m_cgEditorStack->count(); ++i) {
        if (QWidget* w = m_cgEditorStack->widget(i)) {
            w->setSizePolicy(
                QSizePolicy::Ignored,
                (i == pageIdx) ? QSizePolicy::Preferred : QSizePolicy::Ignored);
        }
    }
    m_cgEditorStack->adjustSize();
    m_cgEditorStack->updateGeometry();
}

void PropertyInspectorPanel::syncColorGradingEditorFromSelection()
{
    m_syncingColorGrading = true;
    const auto* layer = findSelectedColorGradingLayer();
    const bool hasLayer = (layer != nullptr);
    if (m_cgOpacitySlider) {
        m_cgOpacitySlider->setEnabled(hasLayer);
    }
    if (m_cgOpacitySpin) {
        m_cgOpacitySpin->setEnabled(hasLayer);
    }

    if (!hasLayer) {
        if (m_cgOpacitySlider) {
            m_cgOpacitySlider->setValue(100);
        }
        if (m_cgOpacitySpin) {
            m_cgOpacitySpin->setValue(100);
        }
        switchColorGradingEditorPage(0);
        m_syncingColorGrading = false;
        return;
    }

    if (m_cgOpacitySlider) {
        m_cgOpacitySlider->setValue(layer->opacity);
    }
    if (m_cgOpacitySpin) {
        m_cgOpacitySpin->setValue(layer->opacity);
    }

    switch (layer->type) {
    case algo::ColorGradingLayerType::BrightnessContrast:
        switchColorGradingEditorPage(1);
        m_cgBcBrightnessSlider->setValue(layer->brightnessContrast.brightness);
        m_cgBcBrightnessSpin->setValue(layer->brightnessContrast.brightness);
        m_cgBcContrastSlider->setValue(layer->brightnessContrast.contrast);
        m_cgBcContrastSpin->setValue(layer->brightnessContrast.contrast);
        m_cgBcLegacyCheck->setChecked(layer->brightnessContrast.useLegacy);
        break;

    case algo::ColorGradingLayerType::Curves: {
        switchColorGradingEditorPage(2);
        const auto ch = static_cast<algo::CurveChannel>(std::clamp(m_cgCurveChannelCombo->currentIndex(), 0, 3));
        m_cgCurveEditor->setChannel(ch);
        m_cgCurveEditor->setControlPoints(layer->curves.points(ch));
        const int selIdx = m_cgCurveEditor->selectedIndex();
        const auto& pts = m_cgCurveEditor->controlPoints();
        const bool validPt = selIdx >= 0 && selIdx < static_cast<int>(pts.size());
        m_cgCurveInSpin->setEnabled(validPt);
        m_cgCurveOutSpin->setEnabled(validPt);
        m_cgCurveDeletePtBtn->setEnabled(m_cgCurveEditor->isSelectedDeletable());
        if (validPt) {
            m_cgCurveInSpin->setValue(pts[static_cast<std::size_t>(selIdx)].x);
            m_cgCurveOutSpin->setValue(pts[static_cast<std::size_t>(selIdx)].y);
        }
        break;
    }

    case algo::ColorGradingLayerType::HueSaturation: {
        switchColorGradingEditorPage(3);
        const auto ch = static_cast<algo::HueSatChannel>(std::clamp(m_cgHsChannelCombo->currentIndex(), 0, 6));
        const auto& cv = layer->hueSaturation.channel(ch);
        m_cgHueRangeSlider->setActive(ch != algo::HueSatChannel::Master);
        m_cgHueRangeSlider->setHueRange(layer->hueSaturation.effectiveRange(ch));
        m_cgHueRangeSlider->setAdjustmentPreview(cv.hue, cv.saturation, cv.lightness);
        m_cgHsHueSlider->setValue(cv.hue);
        m_cgHsHueSpin->setValue(cv.hue);
        m_cgHsSatSlider->setValue(cv.saturation);
        m_cgHsSatSpin->setValue(cv.saturation);
        m_cgHsLightSlider->setValue(cv.lightness);
        m_cgHsLightSpin->setValue(cv.lightness);
        break;
    }

    case algo::ColorGradingLayerType::SelectiveColor: {
        switchColorGradingEditorPage(4);
        const auto ch = static_cast<algo::SelectiveColorChannel>(std::clamp(m_cgScChannelCombo->currentIndex(), 0, 8));
        const auto& cv = layer->selectiveColor.channel(ch);
        m_cgScCyanSlider->setValue(cv.cyan);
        m_cgScCyanSpin->setValue(cv.cyan);
        m_cgScMagentaSlider->setValue(cv.magenta);
        m_cgScMagentaSpin->setValue(cv.magenta);
        m_cgScYellowSlider->setValue(cv.yellow);
        m_cgScYellowSpin->setValue(cv.yellow);
        m_cgScBlackSlider->setValue(cv.black);
        m_cgScBlackSpin->setValue(cv.black);
        m_cgScRelativeRadio->setChecked(!layer->selectiveColor.absolute);
        m_cgScAbsoluteRadio->setChecked(layer->selectiveColor.absolute);
        break;
    }
    }

    m_syncingColorGrading = false;
    refreshColorGradingChannelMarkers();
}

void PropertyInspectorPanel::refreshColorGradingChannelMarkers()
{
    const auto* layer = findSelectedColorGradingLayer();
    if (!layer) {
        return;
    }
    if (layer->type == algo::ColorGradingLayerType::Curves && m_cgCurveChannelCombo) {
        const QSignalBlocker b(m_cgCurveChannelCombo);
        for (int i = 0; i < 4; ++i) {
            const auto ch = static_cast<algo::CurveChannel>(i);
            const QString base = algo::curveChannelName(ch);
            m_cgCurveChannelCombo->setItemText(
                i, layer->curves.isChannelIdentity(ch) ? base : (base + QStringLiteral(" ●")));
        }
    } else if (layer->type == algo::ColorGradingLayerType::HueSaturation && m_cgHsChannelCombo) {
        const QSignalBlocker b(m_cgHsChannelCombo);
        for (int i = 0; i < 7; ++i) {
            const auto ch = static_cast<algo::HueSatChannel>(i);
            const QString base = algo::hueSatChannelName(ch);
            m_cgHsChannelCombo->setItemText(
                i, layer->hueSaturation.channel(ch).isIdentity() ? base : (base + QStringLiteral(" ●")));
        }
    } else if (layer->type == algo::ColorGradingLayerType::SelectiveColor && m_cgScChannelCombo) {
        const QSignalBlocker b(m_cgScChannelCombo);
        for (int i = 0; i < 9; ++i) {
            const auto ch = static_cast<algo::SelectiveColorChannel>(i);
            const QString base = algo::selectiveColorChannelName(ch);
            m_cgScChannelCombo->setItemText(
                i, layer->selectiveColor.channel(ch).isIdentity() ? base : (base + QStringLiteral(" ●")));
        }
    }
}

void PropertyInspectorPanel::syncColorGradingActionStates()
{
    if (!m_cgLayerList) {
        return;
    }
    const int count = m_cgLayerList->count();
    const int row = m_cgLayerList->currentRow();
    const bool hasSelection = (row >= 0 && row < count);
    if (m_cgMoveUpBtn) {
        m_cgMoveUpBtn->setEnabled(hasSelection && row > 0);
    }
    if (m_cgMoveDownBtn) {
        m_cgMoveDownBtn->setEnabled(hasSelection && row + 1 < count);
    }
    if (m_cgDeleteLayerBtn) {
        m_cgDeleteLayerBtn->setEnabled(hasSelection);
    }

    algo::ColorGradingStack effectiveCheck = m_cgStack;
    effectiveCheck.previewEnabled = true;
    const bool canBake = m_cgHasImage && effectiveCheck.hasActiveEffect();
    if (m_cgBakeBtn) {
        m_cgBakeBtn->setEnabled(canBake);
    }
    if (m_cgClearBtn) {
        m_cgClearBtn->setEnabled(!m_cgStack.layers.empty());
    }
}

} // namespace yh::editor
