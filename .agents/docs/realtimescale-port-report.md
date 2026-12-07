# KWin 实时分数缩放回合报告

> 状态：**回合完成，待实机回归**
> 日期：2026-11-10
> 工作区：`/home/astrea/workspace/scale`
> 仓库：`kwin/`（Gerrit：deepin-kde/kwin）
> 交付分支：`port/realtimescale-into-snipe`（基于 `origin/develop/snipe` = `0a2f5766`，6.1.57）
> 来源：`develop/realtimescale` = `c9762a1a`（6.1.58+scale，47 提交）
> 合并基线：`a0bb9485`（2026-09-22）

本文记录 `develop/realtimescale` 回合到 `develop/snipe` 的方案、实施结果和 X11 行为审计。第 1–12 节是合并前的分析与实施指引；第 13 节是 21 个语义提交的实际回合结果；第 14 节是 kwin_x11 行为影响与回归清单。

## 1. 接手先看（TL;DR）

1. **不要用本地 `develop/snipe` 做目标**。本地分支仍停在 `0de7ced2`（6.1.44），
   `origin/develop/snipe` 已经是 `0a2f5766`（2026-11-09，6.1.57），落后 **56 个提交**。
   合并前先 `git fetch origin`，以 `origin/develop/snipe` 为准。
2. **这不是快进合并**。两分支在 **28 个文件**上双方都改过；禁止 `git merge -X ours` /
   `-X theirs`。至少 `screenshot.cpp`、`touchecho.cpp`、`workspacescene.cpp`、
   `x11window.cpp`、`workspace.cpp` 一刀切会直接回退关键功能。
3. **必须先处理的三个 P0/P1**：
   - `Workspace::updateClientArea()` 对普通 X11 窗口无条件跳过
     `checkWorkspacePosition()`，kwin_x11 改分辨率/面板 strut 后窗口可能留在屏幕外；
   - `multitaskviewex`（snipe 新增的大效果）完全不使用 `renderTargetScale()`，
     在 125%/150%/175%/200% 下 viewport/scissor/纹理都会错；
   - `a3d8a966` 的采集帧架构与 rt 的 `screenshot.cpp` 重写正面冲突，必须做语义合并。
4. **rt 的改动对 kwin_x11 绝大多数在 scale=1 下是恒等变换**，真正改变 X11 行为的是
   `updateClientArea` 跳过、Xcursor.size/RESOURCE_MANAGER 写入、最大化重写（目标已有等价实现）。
5. **snipe 新增的 mirror mode 是 X11-only**，与实时缩放不直接冲突，但会与 rt 的
   `workspace.cpp` / `x11window.cpp` / `workspacescene.cpp` / `item.cpp` 冲突，必须完整保留。
6. 交付物：合并后的 `kwin` 树能同时构建 `kwin_wayland` 与 `kwin_x11`，通过第 8 节验证矩阵，
   版本为 `4:6.1.58+scale`（或更高），changelog 保留 6.1.45–57 全部条目。

## 2. 背景与目标

`develop/realtimescale` 从 `a0bb9485` 分出，目标是实现 **运行时分数缩放**
（`wp_fractional_scale_v1` + `wp_viewporter` 的合成器侧支持），并已包含一系列
Xwayland/XSETTINGS、X11 像素几何、scene/阴影/装饰/截图/光标适配。目标是把这些改动
回合到 `develop/snipe`，同时不破坏 snipe 上并行开发的 X11 功能（mirror mode、分屏、
XWayland 快捷键、防截屏采集、multitaskviewex 等）。

**本次交接只要求分析和合并，不要求重新设计分数缩放。** 但合并后必须处理两边架构交汇处
的适配（见第 7.4 节）。

必读材料：

- [项目入口](../../AGENTS.md)：项目分工、评审分支与开发流程。
- `kwin/AGENTS.md` 与 `kwin/.agents/skills/`：kwin 架构与编码规范。
- [实时缩放设计](instant-scale-design.md)、[踩坑记录](scale-pitfalls.md)和 `test-instant-scale` 测试流程。
- [fractional scale 上游调研报告](fractional-scale-upstream-report.md)：上游机制调研。

## 3. 当前分支事实（2026-11-10 fetch 后）

| 项目 | 值 |
|---|---|
| merge base | `a0bb9485`（`fix: Alt+Tab 预览时完全隐藏非选中窗口`，2026-09-22） |
| 目标 `origin/develop/snipe` | `0a2f5766`，2026-11-09，版本 **6.1.57** |
| 目标分叉后提交 | **62** 个 |
| 目标改动规模 | 246 文件，+21110 / −1714 |
| 来源 `origin/develop/realtimescale` | `3af8de2a`，2026-11-05，包含坐标映射协议 |
| 来源本地 `develop/realtimescale` | `c9762a1a`，2026-11-10，版本 **6.1.58+scale** |
| 来源分叉后提交 | 本地 **47** 个；origin **46** 个（本地只多最后一笔版本提交） |
| 来源改动规模 | 105 文件，+3777 / −584 |
| 双方都改过的文件 | **28** 个（见第 6 节） |
| 本地 `develop/snipe` | `0de7ced2`，6.1.44，**落后 origin 56 个提交，禁止作为目标** |

三个“同名/近似”提交：

| 内容 | snipe | realtimescale | 关系 |
|---|---|---|---|
| showfps 按输出计数 | `44722fbb` | `259eb023` | 补丁 ID 相同 |
| evdi 识别/冻结修复 | `41fab80b` | `57c3e77f` | 补丁 ID 相同 |
| DisplayLink 局部拷贝 | `0de7ced2` | `4e283d2d` | **有语义差异**，见第 5.8 节 |

> 合并前请重新 fetch 并重算一次冲突列表，避免远端又前进：
>
> ```bash
> cd kwin
> git fetch origin develop/snipe develop/realtimescale
> MB=$(git merge-base origin/develop/snipe develop/realtimescale)
> git merge-tree "$MB" origin/develop/snipe develop/realtimescale | grep -c "changed in both"
> ```

## 4. realtimescale 改动清单与 X11 影响

图例：

- **W** = 仅 Wayland 服务/协议
- **X** = 仅 Xwayland/XSETTINGS
- **D** = DRM/DisplayLink
- **I** = 共享代码，但 scale=1 下等价（整数缩放也不变）
- **C** = 对 kwin_x11 有实际行为变化

### 4.1 非版本提交逐项

| 提交 | 内容 | 影响 |
|---|---|---|
| `68095238` | 分数缩放总提交：XSETTINGS、X11 native 几何、阴影/圆角/strut、QPA | C/I |
| `2c2ceba6` | GLES 逻辑分辨率截图 | I |
| `fa0865c5` | DRM 光标平面按输出定尺寸 | D |
| `cf05dc29` | chameleon 向 root 发布 deepin 原子 | I |
| `2686b684` | `hasDecoration()` 用 QRectF | I |
| `18d10ee3` | Alt+Tab 选中框只乘一次 scale | I |
| `8c5273d1` | 阴影 padding 对齐设备像素 | I |
| `9293f578` | xdg-shell 小数 buffer 位置 | W |
| `55ae9ee4` | Wayland strut 按逻辑值 | W |
| `4f54c2d2` | XSETTINGS 仅在变化时发布 | X |
| `1736cf6f` | Alt+Tab 纹理按设备像素烘焙 | I |
| `2dbd8512` | 截图预览按场景 scale 渲染 | I（1x 下预览比例也变了，见第 4.3 节） |
| `2586ceda` | Xwayland 取所有输出最大 scale | X |
| `ac577440` | X11 最大化直接 `moveResize(clientArea)` | C，但目标已有 `3fd059bc` |
| `f1c5eb0d` | 面板 strut 按长度 | W |
| `ed06efca` | 发布逐屏 Qt/DPI | X |
| `a9a6f00e` | Xwayland 光标按设备像素 | X |
| `63a92acc` | 发布 Xcursor.size、重载 X11 光标 | C/X |
| `1addc486` | opaque 声明保留小数 | I |
| `0dd0093c` | 装饰按钮按设备像素网格 | I |
| `51fa2efd` | Xwayland 缩放时 X11 几何零 configure | **C/X** |
| `256c10c7` | Wayland 窗口切缩放留在原输出 | W |
| `51f89511` | 混合 DPI 装饰精灵完整 | I |
| `55a35738` | 缩放后相邻输出保持贴合 | W |
| `7f150fad` | preferred scale 未确定时不发送 | W |
| `57c44812` | 允许 DRM cursor 测试时 modeset | D |
| `308736c9` | 停发逐屏 Qt/DPI | X（后被 `764ba8bc` 改回） |
| `4246e36a` | touchecho 按设备像素绘制 | I，但与 snipe 冲突 |
| `e57a1494` | scale override 立即生效 | W/Xwayland |
| `259eb023` | showfps 按输出计数 | I（目标已有等价补丁） |
| `57c3e77f` | evdi 识别/冻结修复 | D（目标已有等价补丁） |
| `4e283d2d` | DisplayLink 局部拷贝/呈现网格 | D（与目标有差异） |
| `764ba8bc` | 逐屏 Qt/DPI，所有屏同一全局 DPI | X |
| `2f01720e` | Xft.dpi 写成 xrdb 的 `name:\tvalue` | C/X |
| `3af8de2a` | `dde_xwayland_coordinate_v1` 映射 | W |
| 12 个版本提交 | changelog/版本 | 合并时只保留一个版本条目 |

### 4.2 对 kwin_x11（原生 X11 会话）的结论

**不会碰到的部分**

- `src/backends/x11/*`、`main_x11.cpp`、X11 输入后端未修改。
- `src/xwayland/xsettings.*`、`fractionalscale`、`xdg-shell`、QPA 插件只链接到
  `kwin_wayland`。
- DRM/DisplayLink/evdi 只在 DRM 后端，kwin_x11 走 X11 后端。
- `WaylandWindow`、`WaylandServer`、`SurfaceInterface` 在 kwin_x11 无运行时路径。

**会被编译/执行，但 scale=1 下等价的部分**

- `x11window.cpp` 的 strut、restore geometry、`notifyNativeGeometryChanged`
- `window.cpp/h` 的 `opaqueRects`、虚函数访问器
- `placementtracker.cpp` 的 X11 native 像素存取
- `workspacescene.cpp` 的设备像素 opaque 裁剪、`mapToDeviceRegion` / `mapToLogicalRegion`
- `shadow` / `windowstyle` / `decoration` 的设备像素取整
- `effects/screenshot`、`alttabthumbnaillist`、`touchecho`、`blur`、`scissorwindow`、
  `wobblywindows`
- `cursor.cpp` 的缓存释放（`reloadX11Cursors()` 在非 Xwayland 直接返回）

这些在 1x 下基本是恒等变换，但 1x 的 `QRectF → QRect`、取整、阴影 padding 仍可能出现
1 像素级差异，属于“需要回归但风险低”。

### 4.3 真正需要修/保护的三处

#### ① `updateClientArea()` 对 X11 窗口的跳过（明确回退）

rt 在 `Workspace::updateClientArea()` 中：

```cpp
if (X11Window *x11Window = qobject_cast<X11Window *>(*it)) {
    if (maximized/fullscreen/tiled) checkWorkspacePosition();
    else x11Window->notifyNativeGeometryChanged();
}
```

这条分支在 **kwin_x11 也会执行**。`initializeX11()`、`addX11Window()`、
`desktopResized()`、面板 strut 变化都会调用 `updateClientArea()`。后果：

- X11 会话改分辨率/旋转后，普通窗口不再被拉回新工作区；
- 面板/dock 新增或改变 strut 后，普通窗口不再避开面板；
- `notifyNativeGeometryChanged()` 只按现有 X 像素反推逻辑几何，不做 `keepInArea`。

**建议修法**：只在“Wayland 模式 + 该窗口输出 scale 确实变化”时走新路径：

```cpp
const bool scaleChanged = kwinApp()->operationMode() == Application::OperationModeWayland
    && hasOutputScaleChanged(x11Window->output());
if (scaleChanged) {
    x11Window->notifyNativeGeometryChanged();
} else {
    (*it)->checkWorkspacePosition();
}
```

这样既保留 Xwayland 缩放时“零 configure”，也保留 kwin_x11 和普通 strut 变化的原有行为。

#### ② `Xcursor.size` / `RESOURCE_MANAGER` 在 kwin_x11 也会写

`updateOutputs()` 末尾无条件调用 `updateXwaylandScale()`；后者先执行
`updateXcursorSize(newScale)`，再判断 scale 是否变化。kwin_x11 下 `newScale=1`，但仍会：

- 往 root `RESOURCE_MANAGER` 写 `Xcursor.size`；
- 调用 `reloadX11Cursors()`（非 Xwayland 直接返回）。

这会覆盖会话/startdde 设置的 Xcursor.size，属于新的 X11 会话副作用。建议把写入限制在
`OperationModeXwayland`，或至少确认与 startdde 的 Xcursor 策略一致。

#### ③ `X11Window::strutRect()` 的 scale 选错（混合 DPI）

`strutRect()` 用：

```cpp
const qreal scale = output()->scale();
```

但 X11 窗口的 native↔logical 其他换算（`Xcb::toXNative` / `fromXNative`、
`getWmOpaqueRegion`、`PlacementTracker`、`notifyNativeGeometryChanged`）都用 **全局
`kwinApp()->xwaylandScale()`（所有输出最大值）**。在 eDP 2.25 + HDMI 1.0 的双屏下，
HDMI 上的 X11 面板 strut 会按 1.0 而不是 2.25 换算，预留区被放大 2.25 倍。
单屏/同缩放双屏不会暴露。建议统一改为 `kwinApp()->xwaylandScale()`。

### 4.4 低风险但需要回归的 X11 行为

- `2dbd8512`：dock 窗口预览从“按长边缩放”改为“保持宽高比装进请求框”，100% 下尺寸也会变；
  测 dock 预览。
- `X11Window::geometryRestore()` / `PlacementTracker` 改为按像素保存：1x 下等价，但
  `frameRectToClientRect` / 装饰高度变化时可能差 1px；测主题切换、最大化还原。
- `1addc486` / `0dd0093c` / `8c5273d1` / `1736cf6f` 等在 1x 下数学等价，但涉及取整；
  按第 8 节做 1.0 回归。
- `screenshot.cpp` 的 GLES 路径在 1x 下也应与旧路径等价；测 X11 截图（逻辑/原生）。

## 5. 对 Xwayland（Wayland 会话下的 X11 客户端）的影响

这是 rt 的主要目标路径，预期行为见[实时缩放设计](instant-scale-design.md)。合并时重点
保护：

- XSETTINGS 管理器（`src/xwayland/xsettings.*`）只链接 `kwin_wayland`，kwin_x11 不受影响。
- `Workspace::updateXwaylandScale()` 取所有输出最大值（`2586ceda`）。
- `X11Window::notifyNativeGeometryChanged()` + `geometryRestore()` 按像素保存（`51fa2efd`）。
- `PlacementTracker` 对 X11 窗口按 native 像素存取。
- `updateClientArea()` 对 X11 窗口跳过 refit（**但需按第 4.3① 节加模式/scale 保护**）。
- `SurfaceItemX11` / `Window::getWmOpaqueRegion` 的 opaque 小数保留（`1addc486`）。
- `X11Window::strutRect()` 的混合 DPI 问题（第 4.3③ 节）。

## 6. 反向：snipe 新改动对实时缩放的影响

snipe 分叉后有 62 个提交，真正与缩放/合并交叉的是下面这些。

### 6.1 已在 snipe 里的“缩放修复”，会造成重复实现

| snipe 提交 | 与 rt 的关系 | 合并策略 |
|---|---|---|
| `3fd059bc` 最大化直接 `moveResize(clientArea)` | 与 rt `ac577440` 同类，且更完整（还改 restore/aspect） | **保留 snipe，丢弃 rt `ac577440`** |
| `bbc4dd0e` touchecho 重绘半径按 scale | rt `4246e36a` 修 GL 顶点/半径设备像素 | **两者合并**，见第 6.5 节 |
| `f84e6dff` 分屏菜单按 DPI 换算 | rt 改 chameleon 按钮设备像素网格 | 两者都保留；冲突在 `chameleonbutton.cpp` / `kwinutils.cpp` |
| `2a820611` / `56f6acf5` zoom/touch | rt 未改 zoom；zoom 已用 `renderTargetScale` | 无直接冲突，补测缩放下的 zoom + touch |

### 6.2 新增 mirror mode（X11 only）

`8b90164d`、`eadc77fb`、`5142428d`、`0a2f5766`：

- DConfig 开关 `org.kde.kwin.mirrormode`，只在 `OperationModeX11` 生效；
- 所有窗口归拢主屏，主屏内容按比例/letterbox 镜像到副屏；
- `_DEEPIN_NET_MIRROR_MODE` 由 KWin 维护；
- 新增 `src/mirrormodecursor.*`，新增 `Workspace::mirrorMode*`、
  `Window::beginMirrorMode/endMirrorMode`、`Window::mirrorModeClampsGeometry`；
- `X11Window::moveResizeInternal` 在 mirror mode 下调用 `keepInArea(primaryArea, true)`；
- `Window::keepInArea` / `keepInRectsArea` 的 `partial` 被 mirror mode 强制打开；
- `WorkspaceScene::paintMirrorModeMirrors()`、`WorkspaceScene::addRepaint()`、
  `Item::scheduleRepaintInternal()` 增加镜像 damage 映射。

**与实时缩放的关系**：mirror mode 只在 kwin_x11 生效，X11 会话 scale=1，所以不与分数缩放
运行路径冲突。但它是**合并冲突高发区**：`workspace.cpp/h`、`window.cpp/h`、
`x11window.cpp`、`workspacescene.cpp/h`、`item.cpp`、`CMakeLists.txt` 都会与 rt 冲突。
必须完整保留 mirror mode 的代码与行为；合并后用 DConfig 开关做一次进入/退出验证。

### 6.3 `multitaskviewex`：完全没有处理 `renderTargetScale`

这是 snipe 最大的新功能（112 文件，+16820 行），但：

- `controller/multitaskviewex.cpp` 的 `paintScreen()` 用 `renderTarget.size()` 设置
  `glViewport`，`ctx.viewportSize` 也是逻辑尺寸；
- `view/glpaintrenderer.cpp` 的 `scissorLogical()` 直接用逻辑坐标；
- `view/backgroundcontrol.cpp` 按 `geometry().size()` 请求壁纸纹理，纹理是逻辑分辨率；
- 整个效果目录里**没有 `renderTargetScale` / `mapToRenderTarget` 调用**。

在 2880×1920、scale=1.75 的输出上，framebuffer 是 2880×1920，但效果会把 viewport 设为
约 1645×1097，只在左下角/错误区域绘制；壁纸/图标还会被放大发虚。该效果
`EnabledByDefault=false`，但一旦启用，125%/150%/175%/200% 下会明显错误。

合并后必须：

1. viewport、origin、scissor 全部乘 `effects->renderTargetScale()`，
   或统一走 `effects->mapToRenderTarget()`；
2. 壁纸、按钮图标、窗口缩略图等纹理按设备分辨率烘焙；
3. 增加一个 `Output::setScale(1.25/2.0)` 的测试。现有测试基本在 1x 下跑。

### 6.4 `a3d8a966` 采集帧架构 vs rt 的 `screenshot.cpp` 重写

snipe `a3d8a966` 把截图/录屏统一到 per-output capture frame：

- `Compositor::prepareCaptureFrame()` / `updateCaptureFrame()`；
- `ScreenShotEffect::paintScreen()` 延迟到 `captureFrameReady` 再截图；
- `blitScreenshot()` 从 capture texture 绑定 framebuffer。

rt `2c2ceba6` + `2dbd8512` 重写了同一个 `blitScreenshot()`：

- `targetSize`、`nativeRect = mapToRenderTarget(geometry)`；
- GLES 也走 `GLFramebuffer::blitSupported()` + `glReadPixels`；
- 窗口预览按场景 native 分辨率渲染再降采样。

两边都改同一个函数，**不能直接选一边**。合并后的结构应是：

1. 保留 snipe 的 `captureFrameForOutput()` → push capture framebuffer；
2. 以 rt 的 `targetSize` / `nativeRect` / GLES 分支为主体；
3. `nativeRect` 是相对于当前 `renderTargetRect` 的**本地设备坐标**，正好与 per-output
   capture texture 匹配；
4. 处理 capture texture 的 Y 翻转（`setYInverted(true)`）与 `convertFromGLImage` 的配合；
5. 分别验证逻辑分辨率、native 分辨率、单屏/双屏、GL/GLES。

如果直接取 snipe 版本，分数缩放下逻辑截图会重新出现 1:1 裁剪/黑图；直接取 rt 版本，
受保护窗口/防截屏的 capture frame 路径失效。

### 6.5 `touchecho`：mapToDisplay、effectScaleFactor、renderTargetScale 三者

- snipe `35320319`：新增 `mapToDisplay()`，处理 zoom 下的显示坐标；`repaint()` 用
  `effectScaleFactor()` 的逻辑半径；
- rt `4246e36a`：`drawCircleGl()` 的圆心、半径、描边乘 `effects->renderTargetScale()`；
- snipe `bbc4dd0e`：重绘半径按 `effectScaleFactor()` 放大。

合并后的正确形式：

```cpp
// GL：先做 zoom 的 mapToDisplay，再乘输出 scale
QPointF pos = mapToDisplay(point.pos);
const float targetScale = effects->renderTargetScale();
centerX = pos.x() * targetScale;
centerY = pos.y() * targetScale;
scaledR = r * effectScaleFactor() * targetScale;
penWidth = 1.0 * effectScaleFactor() * targetScale;
```

`drawCircleQPainter()` 保持逻辑坐标，只做 `mapToDisplay`；`repaint()` 的 damage 仍是逻辑
坐标，半径用 `effectScaleFactor()`，**不要**再乘 `renderTargetScale()`。

### 6.6 `forceDisableRadius`：snipe 删了，rt 还在用

- snipe `a3d8a966` 删除 `Workspace::forceDisableRadius()`、`m_forceDisableRadius`，并从
  `alttabthumbnaillist` 删除调用；
- rt `alttabthumbnaillist.cpp` 仍调用 `forceDisableRadius(true/false)`。

合并时必须采用 snipe 的删除，并同步删掉 rt alt-tab 里的两个调用；否则 `workspace.h`
无声明、`workspace.cpp` 仍定义，直接编译失败。

### 6.7 `blur`：`data.opaque` vs `data.opaqueRects`

snipe `blur.cpp` 仍只缩小 `data.opaque`；rt 新增 `data.opaqueRects`，scene 用后者做裁剪。
合并后必须让 blur 同时缩小两者（rt 已给出实现），否则分数缩放下被 blur 去掉的圆角/边缘
仍被声明为 opaque，背景被剔除，出现黑边。`scissorwindow`、`wobblywindows` 同理，rt 已改，
合并时保留。

### 6.8 DRM DisplayLink：旋转保护不能丢

snipe `0de7ced2` 在 `EglGbmLayer::endFrame()` 中无条件把 damage 转成 native；rt
`4e283d2d` 多了保护：

```cpp
const QRegion nativeDamage = output->transform() == Output::Transform::Normal
    ? output->logicalToNativeRegion(damagedRegion)
    : QRegion(QRect(QPoint(0, 0), m_pipeline->bufferSize()));
```

即**旋转输出仍整帧拷贝**。合并若按目标分支解决，会丢掉这个保护，旋转的 DisplayLink/CPU
拷贝输出可能残影。应保留 rt 这一版。

### 6.9 X11 分屏/最大化/镜像与 native 几何

- `3fd059bc` 已改 `X11Window::maximize()`；rt `ac577440` 是旧版本上同一段代码的另一份
  改写。文本冲突必须保留 snipe 版本，再把 rt 的 `notifyNativeGeometryChanged()` 插到
  `moveResizeInternal` 之前。
- `bac2a58e` / `be0bf3eb` 在 `moveResizeInternal()` 开头加 split resize early-return；
  mirror mode `8b90164d` 在同一函数里加 `keepInArea` 钳制；rt `notifyNativeGeometryChanged()`
  也走 `moveResize()`。三者在同一函数，必须手动按顺序合并。
- 缩放变化期间若正好在分屏拖拽，可能被 early-return 吞掉；概率低，但要在
  “分屏 + 缩放切换”组合下测。

### 6.10 XWayland 全局快捷键（`7d70dc8e`）

- 把 XWayland 按键转发默认值改为 `Combinations`；
- 用扫描码推导 keysym，保留组合输入文本；
- 记录转发的按键并配对释放，避免修饰键残留。

与缩放无关，但它改 `src/xwayland/xwayland.cpp`，与 rt 的 XSETTINGS/cursor 代码同文件冲突。
合并时两边都保留：rt 的 `cursorThemeSize`/XSETTINGS 初始化 + snipe 的
`XwaylandEavesdropping` 按键记录逻辑。

### 6.11 其他 snipe 新改动

| 改动 | 对实时缩放的影响 | 结论 |
|---|---|---|
| `d9c21302` `PAINT_SCREEN_NO_BACKGROUND` | 与 rt `paintSimpleScreen` 重写叠加；若 multitaskviewex 背景绘制错误，会露出旧帧 | 合并时在 rt 的 `if (!visible.isEmpty())` 前加 `!(mask & PAINT_SCREEN_NO_BACKGROUND)` |
| `9077e2b2` multitaskview 缓存 | 缓存 key 含 desktop/screen，窗口 frame 缓存可能跨 scale | 验证运行时切 scale 后重新进入视图 |
| `e6539fb5` blur pass count / `065617fd` DConfig | 不改坐标，但与 rt `opaqueRects` 改同一段 `prePaintWindow` | 保留两者，手动合并 |
| `2a820611` / `56f6acf5` zoom | zoom 已用 `renderTargetScale`；X11 触摸路径是新增 | 无直接冲突，补测缩放下的 zoom |
| `8b34c3cd` / `83a1484c` / `6428c4b9` / `6339f2b5` / `d4301e3d` | 不涉及缩放几何 | 无影响 |
| `44722fbb` / `41fab80b` | 与 rt 补丁相同（showfps/evdi） | Git 可识别等价，无冲突 |
| `f84e6dff` 分屏菜单 DPI | X11 专用 DPI 换算；与 rt chameleon 设备像素网格同文件 | 两者都保留，测 125/150/200 |
| `7d70dc8e` XWayland 快捷键 | 与缩放无关 | 保留，注意 `xwayland.cpp` 冲突 |

## 7. 冲突文件与解决表（28 个）

| 文件 | 冲突内容 | 建议解决 |
|---|---|---|
| `autotests/test_utils.cpp` | 仅格式化差异 | 取目标或 rt 后跑 clang-format |
| `debian/changelog` | 6.1.45–57 vs 6.1.43+scale–58+scale | 手动合并，顶部 `6.1.58+scale`，保留全部条目 |
| `src/CMakeLists.txt` | mirror cursor 源文件 + coordinate mapper 源文件 | 两边都加 |
| `src/backends/drm/drm_egl_cursor_layer.cpp` | rt 光标平面 + 双方 DisplayLink | 保留 rt 的 per-output cursor 与目标 DisplayLink |
| `src/backends/drm/drm_egl_layer.cpp` | DisplayLink `endFrame` | **取 rt 的旋转保护** |
| `src/backends/drm/drm_gpu.cpp` | rt cursor size + evdi | 两边都保留 |
| `src/backends/drm/drm_output.cpp` | rt cursor size + evdi | 两边都保留 |
| `src/composite.cpp` | capture frame + DisplayLink damage | 保留目标 capture 架构，采用 rt 的 `dlPartialDamage`/`copyDamage` |
| `src/core/output.cpp` | `logicalToNativeRegion` + 删除 shm prohibit | 两边都保留 |
| `src/core/output.h` | 同上 | 两边都保留 |
| `src/effects/alttabthumbnaillist/alttabthumbnaillist.cpp` | rt 设备纹理 + snipe 删 `forceDisableRadius` + repaint | 保留 rt 纹理，删除 rt 的 `forceDisableRadius` 调用，保留 snipe repaint |
| `src/effects/blur/blur.cpp` | rt `opaqueRects` + snipe pass count/DConfig/capture cache | 两边都保留，blur 同时缩小 `opaque` 与 `opaqueRects` |
| `src/effects/screenshot/screenshot.cpp` | capture frame + rt GLES/场景 scale | 按第 6.4 节合并 |
| `src/effects/touchecho/touchecho.cpp` | mapToDisplay + GL 设备像素 | 按第 6.5 节合并 |
| `src/libkwineffects/kwineffects.cpp` | `opaqueRects` + `captureFrameGeneration` | 两边都保留 |
| `src/libkwineffects/kwineffects.h` | `opaqueRects` + `PAINT_SCREEN_NO_BACKGROUND`/`inputTransform` | 两边都保留 |
| `src/plugins/kdecorations/deepin-chameleon/chameleonbutton.cpp` | rt 设备像素网格 + snipe 分屏菜单悬停 | 两边都保留 |
| `src/plugins/kdecorations/deepin-chameleon/kwinutils.cpp` | rt 原子发布 + snipe `isShowSplitMenu` | 两边都保留 |
| `src/scene/item.cpp` | rt `opaqueRects` + mirror damage | 两边都保留 |
| `src/scene/workspacescene.cpp` | rt opaque/region 重写 + snipe no-background/capture/mirror | 手动合并，重点：`paintSimpleScreen`、`paint()`、`addRepaint`、mirror |
| `src/scene/workspacescene.h` | `deviceOpaqueRects` + mirror 成员 | 两边都保留 |
| `src/window.cpp` | rt opaque/sendToOutput + snipe mirror/prohibit/quicktile | 两边都保留 |
| `src/window.h` | rt 虚函数/opaqueRects + snipe mirror/split 信号 | 两边都保留 |
| `src/workspace.cpp` | rt scale/updateClientArea + snipe mirror/禁止/分屏菜单 | 手动合并，重点第 4.3① 节 |
| `src/workspace.h` | rt scale helper + snipe mirror/`forceDisableRadius` 删除 | 手动合并 |
| `src/x11window.cpp` | rt native geometry + snipe maximize/split/resize/mirror | 手动合并，按第 6.9 节 |
| `src/x11window.h` | rt geometry override + snipe split/mirror | 两边都保留 |
| `src/xwayland/xwayland.cpp` | rt XSETTINGS/cursor + snipe 全局快捷键 | 两边都保留 |

> 冲突数会随远端更新变化；合并前用第 3 节的命令重新确认。

## 8. 合并实施步骤

### 8.1 准备

```bash
cd kwin
git fetch origin
git status --short          # 必须干净
git switch -c merge/realtimescale-into-snipe origin/develop/snipe
```

确认：

- 目标 tip 仍是 `0a2f5766`（或更新后的 tip）；
- 来源选本地 `develop/realtimescale`（`c9762a1a`，包含 6.1.58+scale 与坐标映射），
  或 `origin/develop/realtimescale`（`3af8de2a`，代码相同但少最后一笔版本提交）。

### 8.2 合并

```bash
git merge --no-commit develop/realtimescale
git status
```

**禁止**：

- `git merge -X ours` / `-X theirs`；
- 在本地 `develop/snipe`（6.1.44）上直接合并；
- 把 `debian/control` 符号链接切换、`build/` 产物、`.pc/` 等带进提交。

### 8.3 解决顺序

1. **编译类**：`forceDisableRadius` 删除、`x11window.h`、`window.h`、`window.cpp`。
2. **架构类**：`composite.cpp`、`screenshot.cpp`、`workspacescene.*`、`xwayland.cpp`。
3. **效果类**：`touchecho.cpp`、`blur.cpp`、`alttabthumbnaillist.cpp`、`chameleonbutton.cpp`。
4. **X11 类**：`workspace.cpp/h`、`x11window.cpp`、mirror mode、`item.cpp`。
5. **杂项**：`test_utils.cpp`、`changelog`、`CMakeLists.txt`、DRM 文件。

### 8.4 合并后适配提交（建议独立成笔，便于评审）

1. `fix(x11): only skip client-area refit for Xwayland scale changes`
   （第 4.3① 节）。
2. `fix(xwayland): use the global xwayland scale for struts`
   （第 4.3③ 节）。
3. `fix(multitaskviewex): render at the output scale`
   （第 6.3 节，viewport/scissor/纹理 DPR）。
4. `fix(x11): keep kwin-owned cursor resources in the X11 session`
   （第 4.3② 节，如果确认要限制）。
5. `chore(x11): drop the unused nativeFloor helper`（如果采用 snipe maximize）。
6. 若 mirror mode 与 rt 的 X11 几何路径有语义冲突，单独一笔修正，不要塞进 merge commit。

### 8.5 版本与 changelog

- 目标 6.1.57；来源 6.1.58+scale。
- 合并后版本用 **`4:6.1.58+scale`**（如果合并期间 snipe 又发 58，则 `6.1.59+scale`）。
- `debian/changelog` 保留 6.1.45–57 全部条目，顶部新增合并条目，列出：
  - 分数缩放合成器侧支持；
  - Xwayland/XSETTINGS/几何/光标；
  - scene/阴影/装饰/截图/Alt+Tab/TouchEcho 适配；
  - 合并自 realtimescale 的 6.1.53–58+scale 修复；
  - 保留 snipe 的 mirror mode、multitaskviewex、防截屏采集、分屏、XWayland 快捷键。

## 9. 验证矩阵

### 9.1 kwin_x11

- [ ] 改分辨率（1920×1080 ↔ 1280×720）和旋转：普通窗口回到工作区（当前会失败，验证第 4.3① 节修复）。
- [ ] 面板/dock 新增、移动、改变 strut：普通窗口避开面板。
- [ ] 最大化/还原、带 size hint 的 X11 窗口、单维最大化。
- [ ] 分屏拖拽 + 同步 resize；分屏 + 最大化/还原。
- [ ] mirror mode：DConfig 开关进入/退出、白名单/黑名单/passthrough、副屏镜像内容、
      指针锁定主屏、`_DEEPIN_NET_MIRROR_MODE` 属性、XRender 下副屏黑底。
- [ ] 截图（逻辑/原生）、dock 预览。
- [ ] 光标主题尺寸 24/32；主题切换。
- [ ] Alt+Tab、touchecho/zoom（X11 触摸路径）。
- [ ] XWayland 全局快捷键（如果 X11 会话也启用 XWayland，按 `7d70dc8e` 的影响说明测）。

### 9.2 kwin_wayland + Xwayland（分数缩放主战场）

- [ ] 1.0 → 1.25 → 1.5 → 1.75 → 2.0 → 1.0 往返：X11 窗口几何不变、零 configure、无黑边。
- [ ] 最大化/还原、单维最大化、平铺。
- [ ] 双屏异缩放（eDP 2.25 + HDMI 1.0）：X11 面板 strut、窗口跨屏、输出相邻。
- [ ] XSETTINGS / Xft.dpi / Qt/DPI 逐屏；Xcursor.size。
- [ ] 截图：逻辑/native、单/双屏、GL/GLES、受保护窗口。
- [ ] 录屏：输出流、区域流、窗口流；cursor hidden；capture frame 在 scale 切换后。
- [ ] 效果：Alt+Tab 缩略图、blur、touchecho+zoom、**multitaskviewex**（125/150/175/200）、
      multitaskview。
- [ ] Wayland 窗口切缩放留在原输出；相邻输出无 dead strip/重叠。
- [ ] 防截屏：受保护窗口在普通/模糊窗口下、Alt+Tab、桌面切换、最大化/最小化/关闭。
- [ ] DRM：evdi、DisplayLink、旋转输出、光标平面。

### 9.3 自动化

- [ ] `test_utils`（冲突文件，至少跑一次）。
- [ ] 与 scene/surface/viewporter/screenshot 相关的现有测试。
- [ ] 如果新增 mirror mode 测试 `test_mirror_mode_mapping`，确认在合并后仍通过。
- [ ] `ninja -C build` 同时构建 `kwin_wayland`、`kwin_x11`，`-DENABLE_WERROR=ON` 下无警告。

## 10. 验收标准

1. `kwin_wayland` 与 `kwin_x11` 都构建通过（Werror 开）。
2. 28 个冲突文件全部按第 7 节解决，无 `ours/theirs` 一刀切。
3. 第 9 节矩阵全部通过；至少覆盖 1.0/1.25/1.5/1.75/2.0 和双屏异缩放。
4. kwin_x11 的窗口管理行为没有回退（尤其改分辨率、面板 strut、最大化/还原、mirror mode）。
5. snipe 的新功能没有回退：mirror mode、multitaskviewex、防截屏采集、分屏、XWayland 快捷键。
6. 版本/changelog 正确，提交信息符合团队规范，Change-Id 保留。
7. 安装只走 `sudo cmake --install build`；重启会话只走 `sudo systemctl restart lightdm`；
   禁止 `qdbus /KWin replace`，禁止 `cp` 覆盖系统库。

## 11. 风险与未决问题

1. **kwin_x11 是否仍是交付会话**：如果是，第 4.3①/② 节必须在合并前修；如果只是保留编译，
   可以降级，但仍建议修，避免隐藏回退。
2. **`updateClientArea` 的保护条件**：只在“Wayland + scale 变化”走新路径，还是在
   “Wayland + 任意 work area 变化”都走？建议前者，保留 Xwayland 在 dock 变化时的
   `checkWorkspacePosition` 行为。
3. **`X11Window::strutRect` 全局 scale**：混合 DPI 是当前未验证场景；如果产品不支持混合
   DPI，可作为已知限制记录。
4. **`multitaskviewex` 的适配范围**：只修 viewport/scissor，还是同时把壁纸/图标纹理按 DPR
   烘焙？如果该效果默认不启用，可先修几何，纹理清晰度另开任务；但启用后必须可用。
5. **merge commit vs rebase**：Gerrit 评审更偏好逐笔改动；如果团队不接受 merge commit，
   需要把 rt 的 47 笔 rebase 到 snipe 上，并丢弃/合并重复的 maximize、DisplayLink、
   touchecho 提交。工作量和冲突解决次数都会显著增加。
6. **版本号**：6.1.58+scale 是否与 snipe 的 6.1.57 发版节奏冲突；合并前确认最新 changelog。

## 12. 关键代码位置索引

| 主题 | 位置 |
|---|---|
| X11 窗口几何权威/零 configure | `src/x11window.cpp`：`notifyNativeGeometryChanged()`、`geometryRestore()`、`setGeometryRestore()` |
| X11 客户区 refit 跳过 | `src/workspace.cpp`：`Workspace::updateClientArea()` |
| Xwayland 全局 scale / XSETTINGS / 光标 | `src/workspace.cpp`：`updateXwaylandScale()`、`updateXcursorSize()`；`src/xwayland/xsettings.*` |
| X11 strut | `src/x11window.cpp`：`strut()`、`strutRect()` |
| 最大化 | `src/x11window.cpp`：`X11Window::maximize()`（目标 `3fd059bc`） |
| opaque 小数 | `src/window.cpp`：`getWmOpaqueRegion()`；`src/scene/surfaceitem_x11.cpp`、`src/scene/workspacescene.cpp` |
| scene 区域/裁剪 | `src/scene/workspacescene.cpp`：`preparePaintSimpleScreen()`、`paintSimpleScreen()` |
| 截图 | `src/effects/screenshot/screenshot.cpp`：`blitScreenshot()`、`takeScreenShot()`、`paintScreen()` |
| Alt+Tab | `src/effects/alttabthumbnaillist/alttabthumbnaillist.cpp` |
| TouchEcho | `src/effects/touchecho/touchecho.cpp`：`drawCircleGl()`、`repaint()`、`mapToDisplay()` |
| Blur | `src/effects/blur/blur.cpp`：`prePaintWindow()` |
| DRM DisplayLink | `src/backends/drm/drm_egl_layer.cpp`：`EglGbmLayer::endFrame()` |
| Mirror mode | `src/workspace.cpp`：`initMirrorMode()`/`enterMirrorMode()`/`exitMirrorMode()`；`src/scene/workspacescene.cpp`：`paintMirrorModeMirrors()`；`src/x11window.cpp`：`moveResizeInternal()` |
| multitaskviewex | `src/effects/multitaskviewex/controller/multitaskviewex.cpp`：`paintScreen()`；`view/glpaintrenderer.cpp`：`scissorLogical()` |

## 13. 参考命令与回合结果

### 13.1 构建（kwin，native 打包，无补丁）

```bash
cd kwin
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INSTALL_PREFIX=/usr \
  -DENABLE_WERROR=ON -DBUILD_TESTING=OFF -DKWIN_BUILD_KCMS=OFF \
  -DEVENTLOG_VERSION=$(dpkg-parsechangelog -S version)
ninja -C build
```

> 需要 autotests 时另建 `build-test` 并开启 `BUILD_TESTING`，不要动生产 build 的配置。

### 13.2 安装与运行时验证

```bash
sudo cmake --install build
sudo systemctl restart lightdm
dde_wloutput setScale <uuid> <value>
# eDP-1 uuid 98421b80-d4d0-5b29-94c7-18ba349397fa
```

- 安装/替换系统产物只走构建系统的 install 目标，**禁止 `cp` 覆盖系统库**。
- 重启 Wayland 会话只走 `systemctl restart lightdm`，**禁止 `qdbus /KWin replace`**。

### 13.3 回合结论

- 已在本地 KWin 仓库创建新分支 `port/realtimescale-into-snipe`，基于 **origin/develop/snipe**（不是落后的本地 develop/snipe）。
- 采用**语义 port**：不做 merge commit，而是把 realtimescale 的 47 个功能/版本提交按子系统归并为 **21 个语义提交**，每个提交都带 `PMS: TASK-394953`，单提交最大 724 行（新增 XSETTINGS 子系统）、其余均 ≤ 456 行。
- 最终树相对 `origin/develop/snipe`：**99 文件，+3249 / −456**。
- `kwin_wayland` 与 `kwin_x11` 在 `Debug + ENABLE_WERROR=ON` 下**全量构建通过**（ninja exit 0，两个可执行文件均成功链接）。
- kwin_x11 行为保护：第 4.3 节的 3 处 P0/P1 回退已全部加上隔离；另修复了 1 处光标缓存释放的 X11 行为差异（详见第 14 节）。

### 13.4 分支同步

```
git fetch --all --prune --tags
origin/develop/snipe         0a2f5766（未变）
origin/develop/realtimescale c9762a1a（由 3af8de2a 更新为本地 6.1.58+scale）
```

- 全部远端分支的 remote-tracking ref 已同步（含 70+ 个 project/release 分支）。
- 本地 `develop/snipe` 仍停在 6.1.44（0de7ced2，落后 56 个提交）且被主 worktree `/home/astrea/repos/kwin` 检出，无法在不动该 worktree 的情况下快进；本分支按合并方案要求直接基于 `origin/develop/snipe` 创建。

### 13.5 提交序列（21 个）

| # | 提交 | 说明 | 主要来源 rt 提交 | 规模 |
|---|------|------|------------------|------|
| 1 | `08cb639b` fix(build): include QtMath for qCeil on Qt5 | V20/Qt5 构建修复（snipe 基线自带缺 include） | —（基线修复） | 2+ |
| 2 | `673cf20d` feat(wayland): apply scale changes at runtime | 分数缩放协议动态更新（preferred scale 门控、override 立即生效） | 7f150fad, e57a1494, 68095238(部分) | 116+ |
| 3 | `309f1199` feat(wayland): add dde coordinate v1 mapper | dde_xwayland_coordinate_v1 坐标映射器 | 3af8de2a | 256+ |
| 4 | `820ba3db` fix(xdgshell): keep strut and buffer logical | xdg-shell strut/小数 buffer 位置按逻辑值 | 9293f578, 55ae9ee4, f1c5eb0d | 20+ |
| 5 | `d661cde6` feat(xwayland): draw cursors in device pixels | Xwayland 光标设备像素 + Xcursor.size 发布 | a9a6f00e, 63a92acc(部分), 68095238(部分) | 135+ |
| 6 | `258c3063` feat(workspace): handle output scale changes | Xwayland 全局 scale/DPI/光标 + 窗口保持原输出 + 相邻输出贴合 + **X11 隔离守卫** | 68095238, 2586ceda, 63a92acc, c131319f, 51fa2efd, 256c10c7, 55a35738 | 456+ |
| 7 | `b5702928` feat(xwayland): add XSETTINGS with per-screen DPI | XSETTINGS 管理器（Xft.dpi/Qt DPI/光标尺寸） | 68095238, 4f54c2d2, ed06efca, 308736c9, 22751b98, c131319f(部分), 63a92acc(部分) | 724+（新文件） |
| 8 | `5d0217aa` feat(scene): keep opaque claims in device pixels | opaqueRects 小数 API + blur/scissor/wobbly 同步 | 1addc486, 68095238(部分) | 223+ |
| 9 | `c9fb5bb7` feat(scene): device-pixel regions in the scene | WorkspaceScene 设备像素裁剪/damage/按屏时间戳 | 1addc486, 4e283d2d(部分) | 200+ |
| 10 | `7c3b0496` fix(decoration): render on the device pixel grid | 阴影/圆角/边框/装饰按钮按设备像素 | 68095238, 8c5273d1, 0dd0093c | 175+ |
| 11 | `f91c490e` feat(x11): keep window geometry in native pixels | X11 native 几何/restore/placement/strut + **strut 全局 scale 修复** | 68095238, 51fa2efd, ac577440(清理) | 173+ |
| 12 | `b7da2f91` fix(chameleon): device-pixel buttons and atoms | chameleon root 原子发布 + 设备像素按钮 + 分屏菜单 hover | cf05dc29, 0dd0093c, 51f89511 | 190+ |
| 13 | `d85d9685` fix(effects): bake Alt+Tab at device pixels | Alt+Tab 缩略图/选中框设备像素烘焙 | 18d10ee3, 1736cf6f | 42+ |
| 14 | `e20cc8a1` fix(effects): render screenshots at scene scale | 截图/窗口预览按场景原生分辨率（含 GLES 与 capture frame 合并） | 2c2ceba6, 2dbd8512 | 95+ |
| 15 | `197062c9` fix(effects): draw touch echo in device pixels | TouchEcho 设备像素圆环 | 4246e36a | 21+ |
| 16 | `19c51b49` fix(drm): size the cursor plane per output | DRM 光标平面按输出 | fa0865c5, 57c44812 | 69+ |
| 17 | `18ae657d` fix(drm): keep full copy on rotated outputs | DisplayLink 旋转输出整帧拷贝保护 | 4e283d2d(旋转保护) | 8+ |
| 18 | `211dc510` fix(qpa): report output scale as DPR | QPA 插件按输出缩放上报 DPR | 68095238(部分) | 137+ |
| 19 | `27222add` fix(effect): scale multitaskviewex output | **合并后适配**：multitaskviewex viewport/scissor/纹理 DPR | —（第 6.3 节适配） | 99+ |
| 20 | `4b55e8be` fix(x11): keep cursor cache release Xwayland-only | **X11 隔离**：光标缓存释放仅 Xwayland | 63a92acc（X11 行为修正） | 9+ |
| 21 | `64c9833f` chore: update version to 4:6.1.58+scale | 版本 4:6.1.58+scale，保留 6.1.45–57 全部 changelog | 12 个版本提交合并 | 102+ |

已按“可合并则合并”的原则处理：showfps（`259eb023`）、evdi（`57c3e77f`）与 snipe 的 `44722fbb`/`41fab80b` 补丁 ID 相同、DisplayLink（`4e283d2d`）与 snipe `0de7ced2` 大部分等价，这些改动在最终树中净变化为 0，未重复提交；rt 的 `ac577440`（最大化）被 snipe `3fd059bc` 取代，仅保留其 `nativeFloor` 清理。

### 13.6 合并与冲突处理

- 两分支在 **28 个文件**上双方都改过；实际文本冲突 **8 个**，全部手工语义解决：
  - `src/effects/screenshot/screenshot.cpp`：保留 snipe per-output capture frame 架构 + rt 的 `targetSize/nativeRect/blitSupported/glReadPixels` 主体（第 6.4 节）。
  - `src/scene/workspacescene.cpp/.h`：设备像素 opaque/区域逻辑 + snipe mirror mode / `PAINT_SCREEN_NO_BACKGROUND` / capture 守卫共存。
  - `src/x11window.cpp`：保留 snipe maximize/split-resize/mirror，叠入 rt native 几何函数（第 6.9 节）。
  - `src/backends/drm/drm_egl_layer.cpp`：采用 rt 的旋转输出整帧拷贝保护（第 6.8 节）。
  - `src/core/output.h`：保持 snipe 对 shm 防截屏旧机制的删除（rt 声明不恢复）。
  - `debian/changelog`：顶部 `4:6.1.58+scale`，6.1.45–57 与 rt 各版本条目全部保留。
  - `autotests/test_utils.cpp`：仅格式差异。
- 其余两侧同改文件按语义复核（`touchecho` 第 6.5 节、`blur` 第 6.7 节、`alttab` 第 6.6 节、`xwayland.cpp` 快捷键与 XSETTINGS 共存、mirror mode 全量保留）。

### 13.7 构建与验证

```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INSTALL_PREFIX=/usr \
  -DENABLE_WERROR=ON -DBUILD_TESTING=OFF -DKWIN_BUILD_KCMS=OFF \
  -DEVENTLOG_VERSION=4:6.1.58+scale
ninja -C build        # BUILD_EXIT:0
```

- `build/bin/kwin_wayland`（106 MB）与 `build/bin/kwin_x11`（96 MB）均链接成功。
- 全量 diff 通过 `git clang-format` 检查（"did not modify any files"）。
- 全树无 conflict marker；`git status` clean。
- **构建环境注意**：V20 系统的 plasma-wayland-protocols 缺少 `dde-xwayland-coordinate-v1.xml`，本机 build 目录通过
  `-DPlasmaWaylandProtocols_DIR=/home/astrea/workspace/scale/kwin/build/local-cmake/PlasmaWaylandProtocols`（指向 `build/local-plasma-protocols`，其中已有该 XML）配置成功。重新 configure 时必须保留该缓存变量，否则 CMake 会报协议文件缺失。
- 未执行安装/重启会话；未做 `BUILD_TESTING=ON` 的自动测试与实机回归（见第 14.6 节）。

### 13.8 工作分支与评审

- 交付分支：`port/realtimescale-into-snipe`（本地，21 个提交，tip `64c9833f`）。
- 评审推送（未执行，供参考）：

  ```bash
  git push origin HEAD:refs/for/develop/snipe
  ```

- 每个提交均含 Gerrit `Change-Id` 与 `PMS: TASK-394953`。

## 14. kwin_x11 行为影响与回归

### 14.1 结论（TL;DR）

1. kwin_x11（原生 X11 会话）的 **scale 恒为 1.0**，`kwinApp()->xwaylandScale()` 在 kwin_x11 恒为 1.0（只有 main_wayland.cpp 设置），因此 rt 的绝大多数 native↔logical 换算在 kwin_x11 下是**恒等变换**。
2. realtimescale 原始改动中有 **4 处会实际改变/回退 kwin_x11 行为**（见第 14.2 节），合并中已**全部加隔离**（见第 14.3 节），最终分支的 kwin_x11 运行路径与 `origin/develop/snipe` 语义一致。
3. 仍有 **5 项低风险非恒等变化**（截图预览构图、装饰按钮图标绘制、阴影圆角 0.5px、按屏 present timestamp、X11 桌面 DPI 条件性缩放）以及 **12 项 1px 级取整风险**，见第 14.4/14.5 节。这些属于“分数缩放一致性”带来的预期取整/视觉差异，**需要实机回归确认**，不是功能回退。
4. 其余约 80% 的 rt 改动是 W（仅 Wayland）/X（仅 Xwayland/XSETTINGS）/D（仅 DRM/DisplayLink）路径，kwin_x11 不执行。

### 14.2 如果不加保护，原始 rt 改动会对 kwin_x11 造成的影响

| 编号 | 原始 rt 改动 | 触发场景 | 对 kwin_x11 的具体影响 |
|---|---|---|---|
| **P0-1** | `51fa2efd`：`Workspace::updateClientArea()` 对普通 X11 窗口跳过 `checkWorkspacePosition()`，改为 `notifyNativeGeometryChanged()` | 改分辨率/旋转、面板/dock 新增或改变 strut、桌面尺寸变化 | 普通 X11 窗口不再被拉回工作区：改分辨率/旋转后可能**留在屏幕外**；面板出现后窗口**不再避开面板**；`notifyNativeGeometryChanged()` 只按现有 X 像素反推逻辑几何，不做 `keepInArea` |
| **P0-2** | `63a92acc`：`updateXwaylandScale()` 在 scale 未变化的早退**之前**无条件调用 `updateXcursorSize()`，向 root `RESOURCE_MANAGER` 写 `Xcursor.size` | kwin_x11 启动、输出变化、光标主题变化 | kwin_x11 会**覆盖会话（startdde）设置的 `Xcursor.size`**，所有 X11 客户端光标尺寸可能被改成 KWin 主题尺寸；属于新的 X11 会话副作用 |
| **P1-3** | `68095238`：`X11Window::strutRect()` 用 `output()->scale()`，而其它 native↔logical 换算用全局 `kwinApp()->xwaylandScale()` | 仅 Xwayland 混合 DPI（如 eDP 2.25 + HDMI 1.0） | 只影响 Wayland 会话中的 Xwayland：低 scale 输出上的 X11 面板 strut 会按错误 scale 换算，预留区被放大（如 2.25 倍）。**kwin_x11 因 scale≡1 不受影响** |
| **P2-4** | `63a92acc`：`Cursor::updateTheme()` 改为 `xcb_free_cursor` 释放缓存 X11 cursor，而 `reloadX11Cursors()` 在非 Xwayland 直接返回 | kwin_x11 光标主题/尺寸切换 | 资源生命周期变化：旧窗口 frame 引用的 cursor 被释放（依赖 X server refcount），且 X11 下不会重建 root cursor。已按“保持原行为”加守卫（见第 14.3 节 M-04） |

### 14.3 最终分支中已实施的隔离（kwin_x11 行为保护）

| 编号 | 位置（最终分支） | 实现 | 对应提交 |
|---|---|---|---|
| M-01 | `src/workspace.cpp:3631` `updateClientArea()` | X11Window 分支仅当 `operationMode() == OperationModeXwayland && hasOutputScaleChanged(x11Window->output())` 且非最大化/全屏/平铺时走 `notifyNativeGeometryChanged()`，其余情况（**kwin_x11 全部情况**、普通 strut 变化）一律 `checkWorkspacePosition()` | `258c3063` |
| M-02 | `src/workspace.cpp:1199` `updateXwaylandScale()`、`:1257` `updateXcursorSize()` | 两函数开头均 `if (operationMode() != OperationModeXwayland) return;`，kwin_x11 不写 `Xcursor.size`/`Xft.dpi`/root `RESOURCE_MANAGER`，不调 `reloadX11Cursors()`（含 Workspace 构造中的调用路径） | `258c3063` |
| M-03 | `src/x11window.cpp:5089` `strutRect()` | scale 统一使用 `kwinApp()->xwaylandScale()`（与 `Xcb::toXNative`/`fromXNative`、`PlacementTracker` 一致）；kwin_x11 下 scale=1 恒等 | `f91c490e` |
| M-04 | `src/cursor.cpp` `freeCachedX11Cursors()` | 仅 `OperationModeXwayland` 下 `xcb_free_cursor`；原生 X11 保持原行为（只清缓存、不释放），`reloadX11Cursors()` 本就仅 Xwayland | `4b55e8be` |
| M-05 | match snipe `3fd059bc` | rt `ac577440` 的最大化改写被 snipe 等价实现取代，合并净变化为零；仅保留其 `nativeFloor` 辅助函数清理 | `f91c490e` |

> 结果：kwin_x11 的 `updateClientArea`、Xcursor/Xft.dpi 资源写入、光标主题切换、最大化、strut 计算均与 `origin/develop/snipe` 一致。

### 14.4 最终分支中 kwin_x11 仍存在的非恒等变化（低风险）

| 编号 | 变化 | 来源 | 影响 | 状态 |
|---|---|---|---|---|
| C-01 | 窗口尺寸截图预览：由“按长边缩放”改为“保持宽高比装入请求框”，并按场景 native 渲染后 GPU 降采样 | `2dbd8512` | **100% 下 dock/窗口预览的尺寸与构图也会变化**（请求框与窗口宽高比不同时最明显）。功能正确性提升，但视觉尺寸与旧版不同，需产品确认 | 无代码防护，需回归 |
| C-05 | `WorkspaceScene::prePaint()` 的 present timestamp 改为按输出记录 | `4e283d2d` | 原生 X11 多屏动画路径变化：避免另一屏时间戳倒退触发无效判定（修复性质）。多屏 X11 动画/刷新需回归 | 共享代码，需回归 |
| C-06 | 装饰按钮图标绘制改为 `QIcon::pixmap` + `drawPixmap` 按设备矩形拉伸（原 `QIcon::paint` 居中绘制） | `0dd0093c`/`51f89511` | **1x 下**按钮图标大小/内边距/位置可能变化（非仅 1px），normal/hover/checked/disabled 各状态需截图对比 | 需回归 |
| C-07 | 阴影/边框圆角半径由 `r-0.5` 改为 `r`、挖孔由 `r+0.5` 改为 `r` | `68095238`/`8c5273d1` | 1x 下窗口圆角/边框有 **0.5px 级**视觉差异 | 需回归 |
| C-09 | `getOsScreenScale()` 乘法移除（windowradius/shadow/border/decorationstyle） | `68095238` | **仅当 kwin_x11 的 X11 桌面 DPI≠96（Xft.dpi>96）时**，圆角/阴影半径/边框宽会按逻辑值缩小；X11 DPI=96 时无变化。若产品支持 X11 DPI 缩放需专项确认 | 条件性，需确认 |

### 14.5 1px 级回归风险清单（scale=1 下）

| 编号 | 位置 | 潜在差异 | 来源 |
|---|---|---|---|
| R-01 | `src/windowstyle/windowshadow.cpp` | 边框圆角/挖孔 0.5px 差异（同 C-07） | `68095238`/`8c5273d1` |
| R-02 | `deepin-chameleon/chameleonbutton.cpp` `drawIcon()` | 图标绘制路径变化，可能 1px+ 视觉差异（同 C-06） | `0dd0093c`/`51f89511` |
| R-03 | `kdecoration/src/decorationbutton.cpp` | `update(rect.toRect())` → `toAlignedRect()`，damage 外扩最多 1px（只多绘不残留） | `0dd0093c` |
| R-04 | `src/scene/decorationitem.cpp` `buildQuad()` | 纹理宽度隐式截断 → `ceil()`，分数尺寸时 +1 texel | `0dd0093c` |
| R-05 | `src/effects/alttabthumbnaillist/*` | 纹理尺寸 `ceil()` 与旧 `QSizeF→QSize` 取整可能差 1px | `1736cf6f`/`18d10ee3` |
| R-06 | `src/placementtracker.cpp`、`x11window.cpp` geometryRestore | 1x 数值等价；主题切换/装饰高度变化时反推 frame 尺寸可能差 1px | `51fa2efd` |
| R-07 | `x11window.cpp` `notifyNativeGeometryChanged()` | 1x 下若装饰尺寸含分数，可能多一次 configure（kwin_x11 中该函数仅 Xwayland 守卫路径可达，实际不执行） | `51fa2efd` |
| R-08 | `workspacescene.cpp` inward 取整 | dpr=1/整数 rect 恒等；分数 item 时 opaque 可能少认 ≤1px（只多绘） | `1addc486` |
| R-09 | `workspacescene_opengl.cpp` `renderPart()` | 1x 整数恒等；分数 partRect 时 damage 外扩 1px | `0dd0093c` |
| R-10 | `effects/screenshot` `blitScreenshot()` | GLX 读回由 `glGetTexImage` 改为 FBO `glReadPixels`；1x 内容应等价，但行序/格式处理错误会整图翻转/偏色 | `2c2ceba6` |
| R-11 | `effects/showfps` 按输出计数 | 该改动与 snipe 已有补丁等价（净零），多屏 FPS 覆盖层表现不变；如后续启用需确认 | `259eb023`（已去重） |
| R-12 | `x11window.cpp` `strut()` 回退端用 `Xcb::toXNative(workspace()->geometry())` | kwin_x11 1x 恒等；若 `xwaylandScale` 意外≠1 会改变 strut 端点 | `68095238` |

### 14.6 kwin_x11 回归验证清单（建议在 X11 会话执行）

1. 改分辨率（1920×1080 ↔ 1280×720）与旋转：普通窗口回到工作区（M-01）。
2. 面板/dock 新增、移动、改变 strut：普通窗口避开面板（M-01）。
3. 最大化/还原、带 size hint 的 X11 窗口、单维最大化；确认 snipe `3fd059bc` 行为保留。
4. 分屏拖拽 + 同步 resize；分屏 + 最大化/还原。
5. mirror mode：DConfig 开/关、白名单/黑名单/passthrough、副屏镜像内容、指针锁定主屏、`_DEEPIN_NET_MIRROR_MODE`、XRender 下副屏黑底。
6. 截图：逻辑/原生、GL/GLES；dock 预览（C-01/R-10）。
7. 光标主题 24/32 切换、窗口边框 hover（M-04）。
8. Alt+Tab、TouchEcho/zoom（X11 触摸路径）（R-05）。
9. 装饰按钮 normal/hover/checked/disabled、深浅主题、窗口圆角/边框（C-06/C-07/R-01/R-02）。
10. 多屏 X11：动画/ShowFPS/混合刷新率（C-05/R-11）。
11. **kwin_x11 启动后检查 root `RESOURCE_MANAGER`：kwin 不应写 `Xcursor.size`/`Xft.dpi`**：
    `xprop -root RESOURCE_MANAGER` 前后对比（M-02）。

### 14.7 说明

- 本清单基于 `origin/develop/snipe`（0a2f5766）与最终合并树的静态代码审计；实机回归尚未执行。
- 完整逐提交审计（47 个 rt 提交 × 文件 × 分类 W/X/D/I/C）见 `.tmp/rt/x11-impact-audit.md`（工作区内部审计文档，234 行）。
- kwin_x11 与 kwin_wayland 均已在 `Debug + ENABLE_WERROR=ON` 下构建通过；X11 行为保证依赖第 14.3 节的 M-01～M-05 隔离代码，若后续修改这些位置需重新评审。

## 15. 优先级备注

如果时间有限，优先保证第 4.3①、6.3、6.4、6.5、6.6、6.8 六项；其余按第 9 节矩阵逐项回归。合并过程中遇到“看起来像通用 bug 修复”的改动，仍按 `AGENTS.md` 的约束理解为分数缩放一致性的一部分，不要当作无关改动删除。
