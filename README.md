# 云画（Yunhua）

面向古籍与书画修复的 Qt 6（C++17 + CMake + vcpkg）桌面软件。

## 环境要求

- Qt 6.8.3 (`C:\Qt\6.8.3\msvc2022_64`)
- Visual Studio 2022 (MSVC x64)
- CMake >= 3.25 + Ninja（VS 2022 已内置）
- vcpkg (`C:\vcpkg`，Manifest 模式 `vcpkg.json`)

## 分层目录结构

```text
yunhua/
├── CMakeLists.txt
├── CMakePresets.json
├── vcpkg.json                         # vcpkg Manifest 依赖清单
├── src/
│   ├── core/                          # [yunhua_core] 64×64 COW 分块内存、色彩与设置（零 QtWidgets）
│   ├── algo/                          # [yunhua_algo] 混合核、校色参数与图像算法（零 QtWidgets）
│   ├── document/                      # [yunhua_doc] 文档模型、图层/组树、选区与历史栈（零 QtWidgets）
│   ├── io/                            # [yunhua_io] .yhproj 工程持久化与图像编解码
│   ├── ai/                            # [yunhua_ai] 在线 AI 自动修复 API 异步客户端
│   ├── editor_kit/                    # [yunhua_editor_kit] QRhiWidget GPU 画布、HSV 色轮、属性面板、组/图层条、工具框架
│   ├── modules/                       # 四大独立业务工作区（互不依赖）
│   │   ├── home/                      #   主启动页
│   │   ├── painting_restore/          #   书画修复工作区
│   │   ├── ancient_book_restore/      #   古籍修复工作区
│   │   └── tutorials/                 #   古籍修复教程 & 书画修复教程
│   └── app/                           # 应用壳层、工作区路由与可执行入口
└── tests/
    ├── core/                          # 分块 COW、色彩与混合单测
    ├── document/                      # 文档图层、Undo/Redo 与工程持久化单测
    └── ui/                            # 主界面、工作区路由与书画修复 UI 交互单测
```

## 构建、测试与运行

```powershell
# 在 VS 2022 Developer PowerShell 中构建并测试
cmake --preset ninja-debug
cmake --build --preset ninja-debug
ctest --preset ninja-debug --output-on-failure

# 启动主界面，或直接进入书画修复工作区
.\build\ninja-debug\yunhua.exe
.\build\ninja-debug\yunhua.exe --workspace painting
```

## Windows 打包与发布

项目已内置完整的 Windows x64 Release 部署与打包链路（自动收集 Qt6 插件、`tls/qschannelbackend.dll`、vcpkg 第三方 DLL、MSVC CRT 与离线 ONNX `models/`）：

```powershell
# 一键构建 Release、整理发布目录、生成绿色便携包 (.zip) 与 Inno Setup 安装程序 (.exe)
powershell -ExecutionPolicy Bypass -File scripts\package_windows.ps1
```

- **产物输出目录**：`out\package\`
  - 独立发布目录：`out\package\stage\yunhua-<version>-win64\`
  - 绿色便携包：`out\package\yunhua-<version>-win64-portable.zip`
  - 单文件安装程序：`out\package\Yunhua-Setup-<version>-x64.exe`（需安装 Inno Setup 6：`winget install JRSoftware.InnoSetup`；未安装时脚本会自动跳过 `.exe` 并保留便携包，安装后可执行 `-SkipBuild -SkipZip` 秒出 `.exe`）
- **自定义应用图标**：将 `.ico` 图标放入 `resources/icons/yunhua.ico` 后重新打包，构建系统与安装程序会自动嵌入。
