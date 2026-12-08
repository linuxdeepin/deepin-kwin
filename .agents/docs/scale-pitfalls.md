# 注意事项与踩坑记录

先确认**客户端后端、窗口状态、所在输出、实际加载的库**，再归因。下表按现场症状查阅；预期行为见[实时缩放设计](instant-scale-design.md)。

| 现象 | 容易误判的地方 | 先查什么 |
|---|---|---|
| 窗口布局正确，图标仍糊 | 屏幕整数 scale 不等于窗口分数 DPR；进程级 DPR 也可能是旧缓存 | 分别看 surface 的 preferred scale、viewport destination、buffer 实际尺寸。检查 QtGui 缓存失效、同尺寸 SHM buffer 复用时的 DPR、是否加载本次构建的插件。 |
| 阴影错开一像素、按钮 hover 露底 | 圆角/偏移经协议传逻辑值；客户端先乘 DPR 会被合成器再乘一次 | 查装饰使用的是否为**窗口所在输出**的 scale。九宫格按设备分辨率烘焙，四边独立对齐；damage 起点 floor、终点 ceil，不分别取整起点和宽度。不要对 opaque 声明也盲目向外扩。 |
| X 窗口切档后裁切，轻推一下就恢复 | 看似应用不响应 DPI，实际可能是新几何配旧纹理映射 | 保持窗口静止，检查首帧有无新 commit、客户区像素尺寸是否改变。只重算 current 状态，不提交 pending buffer/viewport 或触发 frame callback。 |
| X11 窗口内容整体右偏、二维码不居中，像是「buffer 按新缩放、窗口还是旧缩放」 | 容易先怀疑 KWin 没更新 X11 窗口几何；实际可能是客户端窗口尺寸和内部布局用了两套 DPI | 量窗口中心与内容中心。若窗口 `525x735`、内容却按 `600x840` 居中，而 `600/2.0 == 525/1.75 == 300`，就是客户端混用旧档窗口几何和新档布局。对照 KWin 的 `Final frame geometry` 是否为 `native / 当前scale`，并查 Wine `LogPixels` 与应用自身 DPI 缓存。 |
| 副屏普通 X 窗口跳主屏 | 「普通 X 窗口不 resize」不等于「绝不移动」 | 分开测输出 X 原点移动、PlacementTracker 恢复旧布局；另查客户端 ConfigureRequest。不要拿全局矩形 WorkArea 当每输出工作区，也不要用最大化窗口复现普通窗口问题。 |
| `xrdb` 看似正确但 X 应用不跟随 | X 资源与 XSETTINGS 是两条链；微信、Wine 与系统 dxcb 也不是同一客户端 | `Xft.dpi` 的文本分隔必须为冒号加 Tab；XSETTINGS 的 `Xft/DPI` 是 DPI × 1024，逐屏 Qt 键不能残留旧值。标准 blob 不是 deepin 私有格式。区分启动读取、运行时监听和应用自己调整几何。 |
| 只有 X 窗口内箭头小 | 默认箭头可能继承 X root，而非 GTK 字体光标 | 分开测桌面箭头、继承箭头与应用显式创建的光标；检查 root cursor 是否随 Xcursor 资源更新。Wayland 的主题基准尺寸与 DRM 每输出 cursor plane 尺寸也不能混用。 |
| 截图没黑线，实机却透壁纸 | 下采样会掩盖一列设备像素；仅比较灰度也看不出透明 | 用 ScreenShot2 原生图；同状态移到两种背景，按客户区原点对齐比较。测圆角时固定尺寸、阈值和拟合方法，排除最外侧 1–2 px 的正常抗锯齿。 |
| 改了代码，现场毫无变化 | 单实例应用让旧进程开新窗口，或从非会话 shell 启动后回退 xcb | 对照 PID、后端和进程 maps；安装可能移除 RUNPATH，MD5 不同时对比 ELF Build ID。不要用覆盖系统库或重启整个桌面来猜。 |

**案例：企业微信登录窗口缩放后二维码不居中**（2026-12-08）：在 `1.75 → 2.0` 后退出登录，新的 relogin 进程创建了 `525x735` 原生窗口，但内部 logo、二维码和提示文字按 `600x840` 居中，二维码相对窗口右偏约 37px。KWin 按当前 2.0 把窗口解释为 `262.5x367.5` 逻辑几何，并未修改 client 尺寸；`WM_NORMAL_HINTS` 的 min=max 仍是 `525x735`。即 `525x735 = 300x420@1.75`，`600x840 = 300x420@2.0`，根因在客户端/Wine 混用旧窗口几何与新 DPI。企业微信 CEF 日志也出现过 `cur_dpi:168, main process dpi192` 的 DPI 不一致。KWin 只能看到 X window/pixmap 尺寸，无法感知客户端内部的 `600x840` 布局，不能按「窗口大小错」归因给合成器。

**构建前也要排除假阴性**：GTK 的功能探测依赖仓库内的协议 XML，不是系统 wayland-protocols 版本；改 `configure.ac`/`Makefile.am` 要重跑 autogen。quilt 展开后的源码差异不是自己的改动；xwayland 虽是 quilt 包却直改源码。各仓库的构建参数见 `develop-instant-scale` 的本地构建参考。

**跨组件问题**：XSETTINGS 和几何都对但内容不变，先查静态 Qt 或 Wine `LogPixels`；只有壁纸不重绘，查 dde-desktop。副屏候选框错位时查[实时缩放设计](instant-scale-design.md)，不要让前端猜一个全局 DPR。
