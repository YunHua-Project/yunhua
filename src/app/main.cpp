#include "app/AppShellWindow.h"
#include "core/WorkspaceId.h"
#include "editor_kit/tools/ToolManager.h"
#include "modules/ancient_book_restore/AncientBookRestoreWorkspace.h"
#include "modules/painting_restore/PaintingRestoreWorkspace.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QFont>

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("yunhua"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));

    QFont defaultFont(QStringLiteral("Microsoft YaHei UI"));
    defaultFont.setFamilies({
        QStringLiteral("Microsoft YaHei UI"),
        QStringLiteral("Microsoft YaHei"),
        QStringLiteral("Noto Sans SC"),
    });
    app.setFont(defaultFont);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("云画 - 古籍书画修复工具"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption workspaceOpt(
        QStringLiteral("workspace"),
        QStringLiteral("启动时直接进入指定工作区 (home|painting|ancient_book|ancient_book_tutorial|painting_tutorial)"),
        QStringLiteral("name"),
        QStringLiteral("home"));
    const QCommandLineOption imageOpt(
        QStringLiteral("image"),
        QStringLiteral("启动时在书画修复工作区直接打开指定图像或工程文件"),
        QStringLiteral("path"));
    const QCommandLineOption projectOpt(
        QStringLiteral("project"),
        QStringLiteral("启动时在书画修复工作区直接打开指定 .yhproj 工程文件"),
        QStringLiteral("path"));
    const QCommandLineOption toolOpt(
        QStringLiteral("tool"),
        QStringLiteral("启动时自动激活指定工具 (crop|move|lasso|clone|healing|ai|autocolor|color|eyedropper)"),
        QStringLiteral("name"));
    parser.addOption(workspaceOpt);
    parser.addOption(imageOpt);
    parser.addOption(projectOpt);
    parser.addOption(toolOpt);
    parser.addPositionalArgument(
        QStringLiteral("file"),
        QStringLiteral("可选：启动时直接打开的工程 (.yhproj / .yhbook) 或图像文件"));
    parser.process(app);

    yh::app::AppShellWindow window;

    QString projectPath = parser.value(projectOpt).trimmed();
    QString imagePath = parser.value(imageOpt).trimmed();
    const QString target = parser.value(workspaceOpt).trimmed().toLower();

    // 兼容 Windows 双击关联文件或拖拽文件至 yunhua.exe（以位置参数传入）
    if (projectPath.isEmpty() && imagePath.isEmpty() && !parser.positionalArguments().isEmpty()) {
        const QString posPath = parser.positionalArguments().first().trimmed();
        const QString posExt = QFileInfo(posPath).suffix().toLower();
        if (posExt == QStringLiteral("yhproj") || posExt == QStringLiteral("yhbook")) {
            projectPath = posPath;
        } else if (!posPath.isEmpty()) {
            imagePath = posPath;
        }
    }
    if (!projectPath.isEmpty()) {
        if (QFileInfo(projectPath).suffix().compare(QStringLiteral("yhbook"), Qt::CaseInsensitive) == 0) {
            window.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
            window.ancientBookWorkspace()->openBookProjectFile(projectPath);
        } else {
            window.navigateTo(yh::core::WorkspaceId::PaintingRestore);
            window.paintingWorkspace()->openProjectFile(projectPath);
        }
    } else if (!imagePath.isEmpty()) {
        const QString ext = QFileInfo(imagePath).suffix().toLower();
        if (ext == QStringLiteral("yhbook")) {
            window.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
            window.ancientBookWorkspace()->openBookProjectFile(imagePath);
        } else if (target == QStringLiteral("ancient_book")) {
            window.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
            window.ancientBookWorkspace()->openImageFiles({imagePath});
        } else {
            window.navigateTo(yh::core::WorkspaceId::PaintingRestore);
            if (ext == QStringLiteral("yhproj")) {
                window.paintingWorkspace()->openProjectFile(imagePath);
            } else {
                window.paintingWorkspace()->openImageFile(imagePath);
            }
        }
    } else if (target == QStringLiteral("painting")) {
        window.navigateTo(yh::core::WorkspaceId::PaintingRestore);
    } else if (target == QStringLiteral("ancient_book")) {
        window.navigateTo(yh::core::WorkspaceId::AncientBookRestore);
    } else if (target == QStringLiteral("ancient_book_tutorial")) {
        window.navigateTo(yh::core::WorkspaceId::AncientBookTutorial);
    } else if (target == QStringLiteral("painting_tutorial")) {
        window.navigateTo(yh::core::WorkspaceId::PaintingTutorial);
    }

    const QString toolName = parser.value(toolOpt).trimmed().toLower();
    if (!toolName.isEmpty() && window.currentWorkspace() == yh::core::WorkspaceId::PaintingRestore) {
        if (toolName == QStringLiteral("crop")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::Crop);
        } else if (toolName == QStringLiteral("lasso")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::Lasso);
        } else if (toolName == QStringLiteral("move")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::Move);
        } else if (toolName == QStringLiteral("clone")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::CloneStamp);
        } else if (toolName == QStringLiteral("healing")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::SpotHealing);
        } else if (toolName == QStringLiteral("ai")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::AiAutoRestore);
        } else if (toolName == QStringLiteral("autocolor")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::AutoColor);
        } else if (toolName == QStringLiteral("color") || toolName == QStringLiteral("manualcolor")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::ManualColor);
        } else if (toolName == QStringLiteral("eyedropper")) {
            window.paintingWorkspace()->toolManager()->setActiveTool(yh::editor::ToolId::Eyedropper);
        }
    }

    window.show();
    return app.exec();
}
