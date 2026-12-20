# esp32s3zero — ESP32-S3-Nano + 1.69" ST7789V 屏

微雪 ESP32-S3-Nano（ESP32-S3R8，16MB Flash / 8MB PSRAM）驱动 1.69 寸 8 针蓝板 TFT
（ST7789V，240×280，金逸晨模块）的工程。驱动组件复用自 `D:\hardware\esp32s31zero`
（同一块屏在 ESP32-S31-Zero 上已实机验证过）。

## 这块 Nano 有啥坑（快速索引）

刚拿到这块板、还没看后面细节的话，先知道这五条能省几小时：

1. **没有 BOOT 键**。进下载模式 = 短接 **B1(GPIO0) ↔ GND**（左列最底部相邻两脚）再插 USB 上电；
   刷入本工程固件后（console 走 USB-Serial/JTAG），esptool 自动进下载，不再需要短接
2. **出厂 Arduino 固件几秒内休眠，USB 随之卡死**：串口打不开（Windows 错误 31/5），
   拔插无效；按一下 RST 键可短暂复活几秒。彻底解决 = 刷掉出厂固件
3. **pyserial/串口工具默认 RTS=1 对 USB-Serial/JTAG 等于一直按住复位键**——
   表现为"固件在跑但日志一个字都抓不到"。必须以 `rts=False` 打开（用本仓库 capture3.py，
   它还能扛住 app 接管 USB 时的重枚举）
4. **引脚映射 = Arduino Nano ESP32 官方映射**（D13=GPIO48、D12=47、D11=38、B1=0……
   完整两列丝印见下文接线图）
5. **RGB 灯与 SPI 引脚（48/47/38）复用**，刷屏时 RGB 微亮/闪烁是正常现象

## 当前固件：A股盯盘器

- 数据源：腾讯免费行情接口 `http://qt.gtimg.cn/q=...`（无需 key，明文 HTTP 省 TLS 内存；
  返回 GBK 文本、`~` 分隔，只解析数字字段避开中文编码问题）
- 自选列表轮播（默认：上证指数 / 贵州茅台 / 宁德时代），**在 main.c 顶部配置块改**
  （`s_watch[]` 数组，代码前缀 sh/sz/bj；屏上字库仅 ASCII，显示名用英文/拼音）
- 单页布局：当前价大字（自适应缩放）+ 涨跌额/涨跌幅（**A股配色：涨红跌绿**）
  + 开/高/低/昨收 + 数据时间戳；底部本地时间 + LIVE/CLOSED
- 交易时段（工作日 9:15-11:35 / 12:55-15:05）15 秒刷新，休市 120 秒
- 实测（2026-12-20）：WiFi 7s 就绪后立刻首拉，三只标的全部解析正常

### 上一版：桌面时钟 & 天气站

时钟天气版在提交历史里（`git show 9aa6ab1:main/main.c` 可取回）：
WiFi + SNTP 对时 + Open-Meteo 免费天气（HTTPS 无需 key），城市坐标在当时的 main.c 顶部配置块。

## 接线

屏模块 8 针：7 根全走 Nano **右侧排针**（只有 VCC 去左列）：

| 屏引脚 | Nano 排针 | 位置 | GPIO |
|---|---|---|---|
| GND | GND | 右列，D2 和 RST 之间 | — |
| VCC | 3V3 | **左列第 2 脚** | — |
| SCL | D12 | 右列第 1 脚（顶部） | GPIO47 |
| SDA | D11 | 右列第 2 脚 | GPIO38 |
| RES | D5 | 右列第 8 脚 | GPIO8 |
| DC | D4 | 右列第 9 脚 | GPIO7 |
| CS | D3 | 右列第 10 脚 | GPIO6 |
| BLK | D2 | 右列第 11 脚（紧挨 GND） | GPIO5 |

Nano 两列排针完整丝印（从上往下，USB 朝上）：

```
左列                右列
D13  (GPIO48)      D12  (GPIO47) ← SCL
3V3  ← VCC ───────  D11  (GPIO38) ← SDA
B0   (GPIO46)      D10  (GPIO21)
A0   (GPIO1)       D9   (GPIO18)
A1   (GPIO2)       D8   (GPIO17)
A2   (GPIO3)       D7   (GPIO10)
A3   (GPIO4)       D6   (GPIO9)
A4   (GPIO11/SDA)  D5   (GPIO8)  ← RES
A5   (GPIO12/SCL)  D4   (GPIO7)  ← DC
A6   (GPIO13)      D3   (GPIO6)  ← CS
A7   (GPIO14)      D2   (GPIO5)  ← BLK
VBUS (5V)          GND  ←─────── GND
B1   (GPIO0/BOOT)  RST  (复位键引出)
GND                RX0  (GPIO44)
VIN  (6~21V输入)    TX0  (GPIO43)
```

注意：
- **这块板没有 BOOT 键**！进下载模式：短接 B1 与 GND（左列底部相邻两脚）再插 USB 上电，
  烧完后拔掉短接线。烧入我们的固件后（USB Serial/JTAG 控制台），以后可自动进下载
- Nano 的 RGB 灯与 SPI 引脚（48/47/38）复用，刷屏时 RGB 微亮/闪属正常现象
- 避开 GPIO0（BOOT）、GPIO45/46（strapping）、GPIO19/20（USB）、GPIO43/44（UART0）

## 构建 / 烧录

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 build
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 flashmon COMx   # COMx 换成实际串口
```

build.ps1 已处理：Git Bash 调起时清理 MSYS 环境变量、手工设置 IDF v6.1 工具链 PATH、
`ESP_IDF_VERSION`（idf_component_manager 缺它会崩溃）。

## Demo 内容（main.c）

1. 纯色轮播（白黑红绿蓝）— 验证背光、反显、RGB 顺序
2. 整屏填充测速（log 里看 fps）
3. 四方向旋转测试图 — 验证 MADCTL 与 GRAM 偏移（四边框完整可见 = 偏移正确）
4. 彩虹动效 — 看刷新率与撕裂
5. 停在测试图

屏参数：竖屏 240×280，GRAM 240×320，y 偏移 20（横屏 x 偏移 20），0x21 反色，
初始化序列移植自厂家 STM32 例程 `tftlcd.c` 的 `TFT==169` 分支。
