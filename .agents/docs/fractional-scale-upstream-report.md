# Wayland fractional scale 分工调研报告

> 上游协议职责结论基于 KWin 5.27/当前分支和 QtWayland 6.8 源码；本工作区实现状态更新至 2026-11-26（KWin `develop/realtimescale`、QtWayland 本地 `scale` 分支）。QtWayland 5.15 上游本身没有 fractional-scale 客户端支持，工作区通过 Debian 补丁回移。
> 调研目的：厘清 fractional scale 下合成器与客户端的职责，并记录本工作区 backport 的落地状态与已知验证重点。协议行为应以具体版本源码为准，不能将 Qt 6.8 的 API/策略条件直接视为 Qt 5.15 上游行为。

---

## 一、职责分工总览（上游模型）

| 事项 | 合成器 (kwin) 负责 | 客户端 (Qt6) 负责 |
|------|-------------------|-------------------|
| 屏幕的"整数缩放值" | `wl_output.scale = ceil(输出缩放)`（2.5 → **3**） | 仅作为无 fractional 协议时的回退；屏幕 DPR = 该整数 |
| 屏幕的"真实逻辑几何" | `xdg_output.logical_size = 物理尺寸 / 分数缩放`（2.5 → **1152×768**） | `QWaylandScreen::geometry()` 直接用该值 |
| 每个表面的真实缩放 | 发布 `wp_preferred_scale = round(缩放×120)`（2.5 → 300），**按 surface 发送** | 绑定 fractional-scale 对象，收 preferred_scale，设**窗口** DPR = 分数值 |
| 表面在逻辑空间的尺寸 | 合成时取 `viewporter.destination_size` | 设 `viewport destination = 逻辑尺寸`，**buffer 按分数分配**（2.5×） |
| buffer 与 surface 的换算 | `surfaceSize = buffer / bufferScale` 或 viewport dest | fractional 路径**不设 buffer_scale**（保持 1）；整数回退才设 `ceil(scale)` |

## 二、关键源码事实（逐条）

### 1. wl_output.scale —— 合成器发 ceil，且**不被分数缩放"替换"**

upstream kwin（master 与 5.27.4 一致，deepin develop/snipe 基线也一致）：
```cpp
d->scale = std::ceil(handle->scale());          // 2.5 → 3
// scaleChanged: 同样 ceil 后 sendScale
```
Qt6.8 `QWaylandScreen`：
```cpp
void QWaylandScreen::output_scale(int32_t factor) { mScale = factor; }  // 整数
int  QWaylandScreen::scale() const            { return mScale; }
qreal QWaylandScreen::devicePixelRatio() const{ return qreal(mScale); } // 屏幕 DPR = 整数 3
```

**结论**：wl_output.scale 在 fractional 下**照发 ceil 值**，不是"不缩放"；但它的语义降级为"非 fractional 客户端的回退缩放"。**分数缩放信息不经过 wl_output**。

### 2. xdg_output（zxdg_output_v1）—— 逻辑几何走分数，屏幕几何被影响

upstream kwin 5.27.4 xdgoutput：
```cpp
size = output->fractionalGeometry().size();   // = pixelSize / fractional_scale = 1152×768 @2.5
send_logical_size(...);
```
Qt6.8 `QWaylandScreen::geometry()`：xdg_output 已初始化时直接返回 `mXdgGeometry`（即 1152×768）。

**结论**：屏幕的**几何**（QScreen::geometry）确实是"分数化逻辑尺寸"（1152×768）——这是合成器主动发的、分数感知的正确逻辑几何。屏幕**几何**与屏幕 **DPR（3）** 数值不一致（1152×3≠2880），这是上游既成事实；应用的正确途径是**窗口层**拿分数 DPR（2.5），屏幕 DPR(3) 只是保守回退。

### 3. wp_fractional_scale_v1 —— 按 surface 发，只影响窗口

客户端创建窗口表面时（Qt6.8 QWaylandWindow 构造）：
```cpp
if (mDisplay->fractionalScaleManager() &&
    qApp->highDpiScaleFactorRoundingPolicy() == PassThrough) {
    mFractionalScale.reset(...get_fractional_scale(surface));
    connect(...preferredScaleChanged, this, &QWaylandWindow::updateScale);
}
```
收到后（`updateScale`）：
```cpp
qreal preferredScale = mFractionalScale->preferredScale().value_or(1.0); // 2.5
setScale(preferredScale);                  // 只改 WINDOW 的 mScale
```
`setScale`：
```cpp
mScale = newScale;                                          // 窗口 DPR
QWindowSystemInterface::handleWindowDevicePixelRatioChanged(window());  // 窗口级通知
if (mViewport) updateViewport();                            // 设 viewport dest
else if (surface v>=3) mSurface->set_buffer_scale(std::ceil(newScale)); // 无 viewport 才设整数 buffer_scale
```

**结论**：分数缩放**完全发生在窗口/surface 层**，`updateScale/setScale` 不触碰 QWaylandScreen。屏幕 DPR 不变（整数 3）。

### 4. wp_viewporter —— 客户端声明表面逻辑尺寸

Qt6.8：
```cpp
void QWaylandWindow::updateViewport() { mViewport->setDestination(surfaceSize()); }
```
即：buffer 按 2.5× 分配（2880×1920 = 窗口逻辑尺寸×2.5），viewport destination = 逻辑尺寸（1152×768-ish），合成器按 destination 渲染 → 物理尺寸正确。

kwin 合成侧（SurfaceInterface::commit）：
```cpp
if (current.viewport.destinationSize.isValid())   surfaceSize = viewport.destinationSize;
else                                             surfaceSize = buffer / bufferScale;
```

### 5. wl_surface.set_buffer_scale —— 仅整数回退路径使用

fractional+viewport 路径**不设**（保持 1）；仅在无 viewport（无 viewporter/非 fractional）时设 `ceil(scale)`。damage 换算同理走 buffer 坐标。

---

## 三、各协议影响一览

| 协议 | fractional 下 behavior | 屏幕设置受影响？ |
|------|------------------------|------------------|
| `wl_output.scale` | 仍发整数 `ceil(缩放)`（2.5→3）；语义=非分数客户端回退 | 屏幕 DPR=3（保守值，非分数） |
| `zxdg_output_v1.logical_size/position` | `物理/分数缩放`（1152×768） | **屏幕几何=分数逻辑尺寸**（合成器主动发） |
| `wp_fractional_scale_v1.preferred_scale` | 每 surface 发 `round(缩放×120)`（300） | 否——仅窗口 |
| `wp_viewporter` | 客户端设 destination=逻辑尺寸、buffer=分数倍 | 否——仅 surface 渲染 |
| `wl_surface.set_buffer_scale` | 仅无 viewport 回退时设 ceil；分数路径保持 1 | 否 |
| `wl_compositor` | 需 v4+（damage_buffer） | 否 |

**核心结论**：**分数缩放不改变 wl_output.scale 的发送/语义（仍是整数 ceil），也不应改变屏幕 DPR 的值域；屏幕几何由 xdg_output 以分数逻辑尺寸提供；真正的分数缩放完全落在 surface/window 层（preferred_scale + viewporter + 分数 buffer）。**

---

## 四、本工作区实现误区（对照上游）

当前 `qtwayland-opensource-src/debian/patches/feat-add-fractional-scale-support.patch` 没有把 preferred fractional scale 写入 `QWaylandScreen` 的 scale/DPR：屏幕整数 scale 仍来自 `wl_output.scale`，分数值由 `QWaylandWindow::updateScale/setScale` 更新窗口 DPR，viewport destination 随 surface 几何同步。后续 `client-notify-window-device-pixel-ratio-change.patch` 在窗口 DPR 变化时通知 Qt；`fix-shm-buffer-reuse-with-stale-device-pixel-ratio.patch` 阻止 SHM backing store 复用不同 DPR 的旧 buffer。这些补丁均已列入 QtWayland `debian/patches/series`。

因此，旧版报告中“backport 把分数值写进屏幕层”及其作为 dock 双重缩放直接原因的判断，**不符合当前工作树源码，予以撤回**。若仍观察到 dock 位置异常，应继续分别核查 dock 实际读取的 QScreen 几何/DPR、平台插件坐标换算及 shell `set_position` 坐标语义，不能仅凭该旧推断归因。

## 五、工作区实现状态与验证重点（2026-11-26）

1. **QtWayland 客户端路径已实现。** `feat-add-fractional-scale-support.patch` 绑定 fractional-scale 和 viewporter；有 fractional manager 时窗口按 preferred scale 更新，viewport 可用时声明逻辑 destination，否则走整数 `ceil` 的 buffer-scale 回退。Qt 5.14+ 路径另受 `PassThrough` rounding policy 条件限制；Qt 5.11/5.15 分支无该 API 检查。此处是工作区 backport 的行为，不是 Qt 5.15 上游原生支持。
2. **窗口 DPR 更新链已补齐。** `client-notify-window-device-pixel-ratio-change.patch` 发送 `handleWindowDevicePixelRatioChanged()`，覆盖不伴随 screen change 的 preferred-scale 更新；SHM buffer 复用补丁同时核对 buffer DPR，避免相同像素尺寸下沿用旧比例。
3. **KWin 协议职责与报告第一至三节一致。** 当前源码仍以 `ceil(output->scale())` 发布 `wl_output.scale`，xdg-output 使用 `fractionalGeometry()`，preferred scale 乘 120 后发送。该核对不代表所有 shell/输入/装饰行为已端到端验收。
4. **仍需实测。** 按 `test-instant-scale` 验证保持打开的原生 Qt 窗口在 scale 往返中的 DPR 通知、首帧/SHM buffer、全屏缓冲复用、viewport destination 与文字锐度；另外独立核查 dock 位置和真实输入命中。仅编译或协议日志不能替代运行时结果。

> 证据来源：工作区 `qtwayland-opensource-src` 的 `feat-add-fractional-scale-support.patch`、`client-notify-window-device-pixel-ratio-change.patch`、`fix-shm-buffer-reuse-with-stale-device-pixel-ratio.patch` 及其 `debian/patches/series`；KWin `src/wayland/output_interface.cpp`、`src/wayland/xdgoutput_v1_interface.cpp`、`src/wayland/fractionalscale_v1_interface.cpp`。本次仅源码/补丁核对，未执行运行时测试。
