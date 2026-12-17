# 云画（Yunhua）

面向古籍与书画修复的高性能 Qt 6（C++17 + CMake + vcpkg + `QRhiWidget`）桌面软件。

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
