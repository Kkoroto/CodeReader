# CodeReader 真机滚动性能 HDC 采样交接规范（v1.1.0）

> **受众**：连接真机（Windows 11 + HarmonyOS `hdc` 工具链）的助手（`dsh`）与真机测试者。  
> **目标**：量化定位 CodeReader 代码阅读界面（`CodeDisplayCanvas` / `XComponent`）在真机上**上下滑动帧率偏低**的真实瓶颈分布（LTPO 刷屏率上限 vs `mmap/munmap` TLB 开销 vs CPU 文本光栅化 vs 缓存未命中同步排版 vs NAPI/ArkUI 主线程干扰），以便容器侧精准实施最小改动、最高收益的性能优化方案。

---

## 0. 背景与待确认的关键假设

静态审查 `entry/src/main/cpp/render/code_display_canvas.cpp` 已发现 5 个高概率瓶颈，但不同华为手机 SoC / LTPO 屏幕占比差异很大，需要真机实测确认优先级：

1. **LTPO 刷新率被系统锁在 60Hz（或更低）**：当前 `XComponent` 未调用 `OH_NativeXComponent_SetExpectedFrameRateRange(60..120)`，华为 LTPO 帧率仲裁器（HGM）可能将自定义自绘 Surface 降频。
2. **每帧全屏 DMA 缓冲区 `mmap` + `munmap`**：`RenderFrameLocked()` 每帧对 ~10–14 MB DMA 帧缓冲执行一次 `mmap` + `munmap`（触发内核跨核 TLB shootdown）。
3. **纯 CPU 全屏重绘 40–55 行**：`OH_Drawing_TypographyPaint` 每帧重光栅化整屏所有行（无增量滚动复用，也未走 `OH_Drawing_GpuContext` GPU 渲染），且折叠箭头/当前行号每帧新建销毁 `Typography`、矩形每帧新建销毁 `Brush/Rect`。
4. **快速惯性滑动（Fling）时 256 行 LRU 缓存频繁 Miss**：新进入视口的行在 VSync 线程同步执行 `BuildCodeLineTypography`（HarfBuzz 排版 + 多段语法高亮 `TextStyle`）。
5. **每帧换行即回传 `SCROLL_STATE` 给 ArkTS**：快速滑动时每帧触发 NAPI `tsfn` + JSON 解析 + `scheduleDebouncedSessionPersist`。

---

## 1. 环境前置检查

请先在 PowerShell 中确认 `hdc` 可用且真机已连接：

```powershell
# 若 hdc 不在 PATH 中，通常位于 DevEco Studio / Command Line Tools 的 sdk/default/openharmony/toolchains/
hdc list targets
```

预期输出设备序列号（如 `23E022...`）。

创建本次采样输出目录（示例）：

```powershell
$OUT = "D:\CodeReaderPerf\perf_scroll_v1.1"
New-Item -ItemType Directory -Force -Path $OUT | Out-Null
```

---

## 2. 安装待测包（可选：若真机已装最新版本可跳过）

- **注意**：`dist/CodeReader-v1.1.0-unsigned.hap` 是**未签名 HAP**，无法直接 `hdc install`，需先用 DevEco Studio 的 **Debug 签名配置**（或 `hap-sign-tool` debug 证书）签名后再安装；**不要**用 Release `.app` 直接 `hdc install`（鸿蒙真机禁止通过 hdc 安装 Release 签名的包）。
- 若使用 DevEco Studio 打开工程直接点击真机 Run（Release/Debug 配置皆可，**性能测试强烈建议勾选 Release C++ 编译产物**，避免 Debug `-O0` 失真），安装命令参考：

```powershell
hdc install -r "<已Debug签名的HAP路径>\entry-default-signed.hap"
```

---

## 3. 测试前标准操作场景（请务必保持一致）

请在真机打开 **CodeReader**，导入/打开一个**有代表性的中大型源码文件**（建议满足以下两个场景各测一次）：
- **场景 A（常规代码文件）**：约 `500 ~ 2,000` 行，已开启语法高亮（例如本项目的 `WorkspaceStore.ets` 或 `code_display_canvas.cpp`），**自动换行 = 关**，深色/浅色均可（记录当前设置）。
- **场景 B（开启自动换行对比）**：同一个文件，将顶栏切换为 **换行:开**（对比 softWrap 对帧率的影响）。

每次采集开始后，在代码阅读区进行连续 **6~8 秒** 的真实手法操作：
- 前 3 秒：单指中等速度连续上下拖动；
- 后 4 秒：用力向上/向下快速甩动（触发惯性缓停 Fling）并贴边回弹。

---

## 4. 核心采集步骤（请逐项执行并保存到 `$OUT`）

### Step 1：采集设备型号、系统版本、屏幕分辨率与刷新率配置

```powershell
$infoFile = "$OUT\01_device_and_display.txt"
"=== Device & OS ===" | Out-File $infoFile -Encoding utf8
hdc shell "param get const.product.model; param get const.product.software.version; param get const.ohos.apiversion" | Out-File $infoFile -Append -Encoding utf8
"=== Display & RenderService Screen ===" | Out-File $infoFile -Append -Encoding utf8
hdc shell "hidumper -s 10 -a 'screen'" | Out-File $infoFile -Append -Encoding utf8
"=== App Process Info ===" | Out-File $infoFile -Append -Encoding utf8
hdc shell "pidof com.koroto.ohcodereader" | Out-File $infoFile -Append -Encoding utf8
```

### Step 2：获取当前 XComponent Surface 名称并采集实时滚动 FPS（最关键指标）

1. 先停留在 CodeReader 代码阅读界面（已打开代码文件），列出当前窗口的 Surface 节点名：

```powershell
hdc shell "hidumper -s 10 -a 'surface'" | Select-String -Pattern "ohcodereader|code|XComponent|Surface" -Context 0,2 | Out-File "$OUT\02_surface_list.txt" -Encoding utf8
Get-Content "$OUT\02_surface_list.txt"
```

2. 找到应用窗口或 XComponent 对应的 Layer/Surface 名称（例如 `com.koroto.ohcodereader` 或 `CodeViewport...` 或 `DisplayNode`），也可以直接对默认主屏刷新率与该窗口测 FPS：

```powershell
# 清空旧统计 -> 立即开始在手机上连续上下滑动 6 秒 -> 导出 FPS 帧间隔统计
hdc shell "hidumper -s 10 -a 'fps -clear'"
# 若上一步查到了具体 surface 名（如 <SURFACE_NAME>），同时执行：
# hdc shell "hidumper -s 10 -a 'fps <SURFACE_NAME> -clear'"

Write-Host ">>> 请立刻在真机代码阅读区持续上下滑动 + 快速 Fling 约 6 秒..."
Start-Sleep -Seconds 6

hdc shell "hidumper -s 10 -a 'fps'" | Out-File "$OUT\03_fps_screen_sceneA.txt" -Encoding utf8
# 若有具体 surface 名，也导出该 surface 的逐帧间隔（-r 为最近帧时间戳）:
# hdc shell "hidumper -s 10 -a 'fps <SURFACE_NAME>'" | Out-File "$OUT\03_fps_surface_sceneA.txt" -Encoding utf8
```

> **提示**：请同步记录你在场景 A（换行:关）和场景 B（换行:开）下的肉眼主观流畅度及大致卡顿瞬间（如“刚起手卡”还是“快速甩动一直掉帧”）。

### Step 3：采集 8 秒 `hitrace`（精确看到 VSync 间隔、渲染耗时、RenderService 合成与丢帧）

```powershell
Write-Host ">>> 1 秒后开始录制 8 秒 hitrace，请持续上下滑动 + 快速 Fling（场景 A：换行关）..."
Start-Sleep -Seconds 1
hdc shell "hitrace -t 8 -b 32768 --overwrite graphic ace app sched freq idle -o /data/local/tmp/cr_scroll_sceneA.ftrace"
hdc file recv /data/local/tmp/cr_scroll_sceneA.ftrace "$OUT\04_hitrace_sceneA.ftrace"
hdc shell "rm -f /data/local/tmp/cr_scroll_sceneA.ftrace"
```

（若 `cr_scroll_sceneA.ftrace` 体积较大，最终打包为 `.zip` 时会自动高倍压缩。）

### Step 4：采集 6 秒 `hiperf` CPU 热点调用栈（精确区分 `mmap`/`TypographyPaint`/`BuildCodeLineTypography` 占比！）

这是**最能一锤定音**的数据——直接告诉我们在滚动的 6 秒里，CPU 时间究竟花在了哪几个 C++ 函数上：

```powershell
$APP_PID = (hdc shell "pidof com.koroto.ohcodereader").Trim()
Write-Host "Target PID = $APP_PID"
Write-Host ">>> 1 秒后开始 6 秒 hiperf 采样，请持续上下快速滑动 + Fling（场景 A）..."
Start-Sleep -Seconds 1

hdc shell "hiperf record -p $APP_PID -d 6 -f 1000 --call-stack dwarf -o /data/local/tmp/cr_perf.data"
# 在手机端直接生成可读热点文本报告（按函数自耗时与总耗时排序）
hdc shell "hiperf report -i /data/local/tmp/cr_perf.data --sort comm,dso,symbol -n --limit-percent 0.5" | Out-File "$OUT\05_hiperf_report_sceneA.txt" -Encoding utf8
# 也导出带调用链的精简版（前 300 行足够定位）
hdc shell "hiperf report -i /data/local/tmp/cr_perf.data -g --limit-percent 1.0" | Select-Object -First 400 | Out-File "$OUT\05_hiperf_callgraph_sceneA.txt" -Encoding utf8
hdc shell "rm -f /data/local/tmp/cr_perf.data"
```

> **兜底**：如果真机权限不允许 `hiperf` 采样商业/非调试进程（报 permission denied），请改用 Debug 签名包重试，或在报告中注明 `hiperf unavailable` 即可，有 `hitrace` + `hidumper fps` 我们同样能准确定位。

### Step 5：采集滚动期间的 `hilog`（检查是否有异常频繁告警、Fence 超时或内存抖动）

```powershell
hdc shell "hilog -r"
Write-Host ">>> 请上下滑动 4 秒..."
Start-Sleep -Seconds 4
hdc shell "hilog -x -P $APP_PID" | Out-File "$OUT\06_hilog_app_sceneA.txt" -Encoding utf8
```

### Step 6：（可选但强烈推荐）重复 Step 2 测一次场景 B（换行:开）

```powershell
hdc shell "hidumper -s 10 -a 'fps -clear'"
Write-Host ">>> 请将阅读区切换为【换行:开】，连续上下滑动 + Fling 约 6 秒..."
Start-Sleep -Seconds 6
hdc shell "hidumper -s 10 -a 'fps'" | Out-File "$OUT\07_fps_screen_sceneB_softwrap.txt" -Encoding utf8
```

---

## 5. 打包回传规范

1. 在 `$OUT` 中附带一个简短的 `00_notes.txt`，写明：
   - 测试设备型号 & 系统版本（如 Mate 60 / Pura 70 / HarmonyOS NEXT 5.x）
   - 测试的文件名、行数、字体大小（如 `13fp`）、主题（亮/暗）、是否开启了自动换行
   - 主观体感描述（例如：慢滑顺但快甩卡 / 始终只有 40-60 帧感 / 拖到边界回弹掉帧等）
2. 将整个 `$OUT` 压缩为 **`perf_scroll_v1.1.zip`**，放回工作区目录：
   ```text
   CodeReader/UserReport/perf_scroll_v1.1.zip
   ```
3. 交付后，容器侧将直接解析 `fps` + `hitrace` + `hiperf` 数据，给出精确毫秒级瓶颈拆解并直接实施针对性渲染优化！
