# 视频转 PNG — Video to PNG Frame Extractor

基于 **Dear ImGui + DirectX 11 + FFmpeg API** 的视频帧提取工具。从视频中按指定数量/时间间隔/帧间隔抽取 PNG 图片。

A video frame extraction tool using **Dear ImGui + DirectX 11 + FFmpeg API**. Extract PNG frames from videos by count, time interval, or frame step.

---

## 📥 直接下载 / Download

> **[⬇ 下载 v1.0 (免编译)](https://github.com/pingkong16/video-to-png/releases/download/v1.0/video-to-png-v1.0.zip)**
>
> 解压后直接运行 `视频转png.exe`，无需安装 Visual Studio 或 FFmpeg。
> 更多版本见 [Releases](https://github.com/pingkong16/video-to-png/releases)。

---

## 功能特点 / Features

- 🎬 **支持多种视频格式** — MP4, AVI, MKV, MOV, WMV, FLV, WebM, M4V, TS, MTS 等
- 🖼️ **三种抽帧模式**:
  - **按数量均匀提取** — 从视频中均匀抽取 N 张帧
  - **按时间间隔(秒)** — 每隔 N 秒抽取一帧
  - **按帧间隔** — 每隔 N 帧抽取一帧
- ⚡ **多线程并行处理** — 支持 1~16 线程加速
- 🖥️ **拖拽支持** — 直接拖拽视频文件到窗口即可加载
- 📂 **自动输出目录** — 默认在视频同目录下创建 `frames_<视频名>` 子文件夹
- 🎨 **中文界面** — 基于 Dear ImGui 的 DPI 感知 GUI

---

## 系统要求 / Requirements

| 项目 | 要求 |
|------|------|
| **操作系统** | Windows 10+ (x64) |
| **编译器** | Visual Studio 2022 (v143 工具集) |
| **Windows SDK** | 10.0+ |
| **FFmpeg** | 7.x shared build (x64) — 见下方安装说明 |
| **DirectX** | DirectX 11 (系统自带) |

---

## 快速开始 / Quick Start

### 1. 克隆仓库 / Clone

```bash
git clone https://github.com/pingkong16/video-to-png.git
cd video-to-png
```

### 2. 安装 FFmpeg 共享库 / Install FFmpeg Shared Libraries

本项目在编译时需要 FFmpeg 头文件和 `.lib` 导入库（已在 `ffmpeg-master-latest-win64-gpl-shared/` 中包含），
运行时需要 FFmpeg DLL 文件。请按以下步骤获取 DLL：

**方法一（推荐）：从官方下载**

从 [gyan.dev FFmpeg builds](https://www.gyan.dev/ffmpeg/builds/) 下载 `ffmpeg-release-full-shared.7z`，解压后将 `bin/` 目录下所有 `.dll` 文件复制到以下两个位置：
- `ffmpeg-master-latest-win64-gpl-shared/bin/`
- 编译后的 `.exe` 同目录（例如 `x64/Release/`）

**方法二：运行设置脚本**

```bash
setup_dependencies.bat
```

该脚本会引导你下载并放置所需的 FFmpeg DLL 文件。

**所需 DLL 列表：**
- `avcodec-62.dll`
- `avdevice-62.dll`
- `avfilter-11.dll`
- `avformat-62.dll`
- `avutil-60.dll`
- `swresample-6.dll`
- `swscale-9.dll`

### 3. 打开并编译 / Build

1. 用 **Visual Studio 2022** 打开 `视频转png.sln`
2. 选择 **Release | x64** 配置
3. 按 `Ctrl+Shift+B` 或点击「生成 → 生成解决方案」
4. 编译输出位于 `x64/Release/视频转png.exe`

### 4. 运行 / Run

确保 FFmpeg DLL 文件在 `.exe` 同目录下，然后双击运行 `视频转png.exe`。

---

## 使用说明 / Usage

1. 点击「**选择视频...**」选择视频文件（或直接拖拽视频到窗口）
2. 设置输出目录（默认为 `frames_<视频名>` 子目录）
3. 选择抽帧模式并设置参数：
   - **按数量均匀提取** → 设置输出帧数（1~总帧数）
   - **按时间间隔** → 设置间隔秒数
   - **按帧间隔** → 设置每隔多少帧取一帧
4. 点击「**开始转换**」运行提取
5. 输出文件命名格式: `frame_0001.png`, `frame_0002.png`, ...

---

## 项目结构 / Project Structure

```
video-to-png/
├── main.cpp                     # 主程序源码
├── 视频转png.sln                # Visual Studio 解决方案
├── 视频转png.vcxproj            # Visual Studio 项目文件
├── 视频转png.vcxproj.filters    # 项目文件筛选器
├── imgui-master/                # Dear ImGui 库 (v1.91+)
│   ├── imgui.cpp / imgui.h
│   ├── imgui_draw.cpp / imgui_internal.h
│   ├── imgui_tables.cpp / imgui_widgets.cpp
│   ├── imstb_*.h               # 内部依赖头文件
│   └── backends/
│       ├── imgui_impl_win32.cpp/.h
│       └── imgui_impl_dx11.cpp/.h
├── ffmpeg-master-latest-win64-gpl-shared/  # FFmpeg 7.x 共享库
│   ├── include/                 # FFmpeg C 头文件
│   ├── lib/                     # .lib 导入库
│   └── bin/                     # DLL 文件（需自行下载，见安装说明）
├── setup_dependencies.bat       # 依赖安装脚本
├── .gitignore
└── README.md
```

---

## 技术栈 / Tech Stack

| 技术 | 用途 |
|------|------|
| **C++17** | 主语言 |
| **Dear ImGui** | GUI 框架 |
| **DirectX 11** | 图形渲染 |
| **FFmpeg (libavformat / libavcodec / libswscale)** | 视频解码 + PNG 编码 |
| **MSVC v143** | 编译器 |
| **Win32 API** | 文件对话框、拖拽、文件夹打开 |

---

## 许可证 / License

- 本项目源码采用 **MIT License**
- **Dear ImGui** — [MIT License](imgui-master/LICENSE.txt)
- **FFmpeg** — [LGPL/GPL](ffmpeg-master-latest-win64-gpl-shared/LICENSE.txt)

---

## 作者 / Author

**pingkong16** — [GitHub](https://github.com/pingkong16)
