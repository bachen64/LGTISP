# LGTISP —— LGT8F328P NANO 版 AVRISP 编程器

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

跑在 LGT8F328P NANO 上的 STK500 / AVRISP 兼容编程器，通过 LGT 专有的 SWD 接口
对目标 LGT8FX8P 芯片整片擦写。fork 自 ArduinoISP / LarduinoISP。

## 快速接线（一图看懂）

![LGTISP wiring diagram](docs/wiring-diagram.png)

| 编程器 LGTISP（LGT NANO） | 目标 6 针 SWD 座 | 线色（示意） |
|---|---|---|
| D4（SWC） | SWC（上排右） | 紫 |
| D5（RST） | RST（上排中） | 橙 |
| D7（SWD） | SWD（上排左） | 绿 |
| 5V | 5V（下排中） | 红 |
| GND | GND（下排右） | 黑 |
| — | NC（下排左） | 不接 |

目标板上的 6 针（2×3）SWD 座定义：

```
上排：SWD | RST | SWC
下排：NC  | 5V  | GND
```

编程器上还需把 **RST–5V 跳帽**插到它自己 6 针座的**中间一对**（上 RST、下 5V），
仅在刷编程器自身时才拔。线色仅为示意，实际以引脚标签为准。

三步即可：

1. 编程器插 RST–5V 跳帽；
2. 按上表接 5 根线；
3. `pio run -t upload`，app 与 optiboot 自动一次写入。

## 硬件与引脚

| 功能 | NANO 引脚 | 说明 |
|---|---|---|
| SWC（时钟） | D4 | → 目标 SWC |
| SWD（数据） | D7 | → 目标 SWD |
| 目标 RESET | D5 | → 目标 RESET |
| 电源 | 5V / GND | 与目标共地 |
| 状态灯 | D13（板载 LED） | 编程时亮 |

串口 115200 8N1，板载 CH340 枚举成 COM 口（重插后可能变，需核对）。

**为什么不能用一根 6 针直通排线对插两个 SWD 座？** 编程器固件是在
`D4/D5/D7`（即 `PD4/PD5/PD7`）上软件位拨 SWD 时序；而芯片自身的硬件 SWD 外设
在 `PE0`(SWC=D22)、`PE2`(SWD=D23)，外部复位在 `PC6`(D27)，板上 6 针座连的正是
这组硬件脚（依据框架 `variants/standard/pins_arduino.h` 及 LGT 引脚对照表）。
所以编程器自己的 6 针座并不被固件驱动，必须从它的 D4/D5/D7 长排针引线到目标
6 针座（即上面的接法）；两块板的 6 针座直接对插不会工作。

## 跳帽（重要）

RST–5V 跳帽的作用是把 RESET 钳在 5 V，让 CH340 的 DTR 无法复位，编程器才能独占
串口稳定工作。

**跳帽在位时不要按板载 RESET 按钮。** 按钮把 RESET 短到 GND，等于把 5 V 直接短到
GND —— 会触发 USB 过流保护、整板掉电重连（电脑"滴答"一声就是这个）。要重启编程器：
**拔插一次 USB 线做上电复位**。

**板载 RESET 键并不能让 app 跑起来**（源码依据）。芯片上 0x7400 的 optiboot 只在
WDRF / BORF / PORF 三种复位后才跳 app（`lgt8fx8p\optiboot.c` 453–456 行）：

```c
ch = MCUSR; MCUSR = 0;
if (ch & (_BV(WDRF) | _BV(BORF) | _BV(PORF)))
    appStart(ch);
```

外部复位（EXTRF，即 RESET 键、跳帽拔掉时串口开关造成的 DTR 边沿）不在名单里，
芯片进入 STK 等待循环。所以**刷完编程器自身后必须拔插 USB**（跳帽插回后上电复位
PORF 才会跳 app）；按 RESET 只会把它留在 bootloader 里，看着像"固件没跑起来"。

**跳帽拔掉时的副作用**：RESET 直接连到 CH340 的 DTR，串口一关闭 DTR 落下就把 MCU
按在复位态；再打开就是一次外部复位，芯片停在 optiboot 里（应答版本 5.0，不是 app
的 6.x）—— 看着像"固件坏了"，其实是 bootloader。所以验证编程器 app 行为时跳帽必须
短接 + 拔插 USB；只有刷编程器自身时才拔跳帽。

## 一个 env，三种物理路径（6.8 起）

`platformio.ini` 只有一个 env `LGTISP`，**不指定 `upload_protocol`**（用板级默认
arduino），也不需要 `-F` / `upload_flags`。具体走哪条由接线 / 端口决定，命令都是：

```
pio run -t upload
```

1. **刷编程器自身固件** —— 走编程器板自己的 bootloader，上传前**必须拔掉 RST–5V
   跳帽**（短接时复位被钳在 5V，进不了 bootloader）；
2. **经编程器 SWD 刷目标**（app 或 boot，目标无 bootloader 也能一次刷成）——
   RST–5V 跳帽**短接**、目标接好；
3. **走目标板自己的 optiboot 刷固件** —— USB 直连目标板，由目标 bootloader 处理。

## 全自动补写引导区（路径 2 的内部机制）

- **整片擦除发生在编程器固件内部**：`'P'` 先进读模式 PMODE，首次页写时自动重启为
  写模式并执行 `SWD_ChipErase()`，与 avrdude 加不加 `-D` / `-e` 无关。目标原有
  bootloader 一并被擦；
- **只给 app hex**：`LIVE_PATCH_CODE` 在写 page 0 时把 app 复位向量搬到 WDT 槽
  `0x0018`、在 `0x0000` 写 `jmp 0x7400`；`'Q'`（LEAVE_PROGMODE）前 `inject_bootloader()`
  把内嵌 optiboot 写到 `0x7400..0x77FF`，逐页读回校验，任何失配回 `STK_FAILED`；
- **给 bootloader 本体 / 合并镜像**：page 0 已是 `jmp 0x7400`（`0C 94 00 3A`），
  `image_is_boot` 置真，跳过向量搬移和注入，避免 `0x7400 ⇄ 0x0018` 死循环；
- 内嵌 `BOOT_IMAGE` 由 `tools/gen_boot_image.py` 从 `firmware/optiboot_lgt8f328p.hex`
  生成，是 **115200 版** optiboot（1024 字节 blob，md5 `c2e9dd6d301a34eab24c8affdec76bf3`）。

## 签名与协议：6.8 起与协议无关

avrdude 的 `arduino` 驱动是 `stk500v1` 的薄壳：`arduino.c` 先调用 `stk500_initpgm`
继承全部函数，只覆写 `read_sig_bytes` / `open` / `close`。线上 STK 报文的唯一差异是
取签名的帧形态：

| 驱动 | 签名帧 | 6.8 起编程器回应 |
|---|---|---|
| `-c arduino` | 2 字节帧 `75 20`（STK_READ_SIGN） | `1E 95 0F` |
| `-c stk500v1` | 6 字节帧 `56 30 00 n 00 20`（STK_UNIVERSAL） | `1E 95 0F` |

`0x1E 0x95 0x0F` 是 ATmega328P、ATA6614Q、LGT8F328P 三器件共通的签名。两条路径
统一回真实签名后，协议不再区分意图，单 env 即可。

**有意接受的代价**：协议不再提供"误插保护"。本想走目标板 optiboot 却错指编程器时，
会真的进 PMODE 并整片擦除；但 app + boot 会被完整写回，结果仍是可自启动的整片，
不会变砖。（`arduino_open` 的 DTR 自动复位脉冲在 RST–5V 跳帽短接时被物理阻断，
编程器本身不受影响。）

## PC 端合并镜像（可选，非必需）

`tools/make_image.py` 可在 PC 上把 app + optiboot 合并成单镜像（默认路径
`.pio/build/LGTISP/`）；`flash-full.bat` 一键编译 → 合并 → 烧写。全自动补写普及后，
多数场景直接给 app hex 即可，不必再手动合并。

## 自检

跳帽**短接** + 拔插 USB（芯片稳定跑 app），下面两条现在都应打印
`Device signature = 1E 95 0F` 且 **exit 0**：

```
avrdude -c arduino   -P COMx -b 115200 -p m328p -v
avrdude -c stk500v1  -P COMx -b 115200 -p m328p -v
```

版本号：`STK_GET_PARAMETER` `0x81` = 6（major）、`0x82` = 8（minor）。
注意发命令前目标板必须插好上电，否则停在
`stk500_program_enable(): failed to enter programming mode`，走不到签名。

## 版本历史

- **6.8**：arduino 与 stk500v1 两条签名路径统一回 `1E 95 0F`，取消 `1E 95 0A`
  拒绝闸；platformio.ini 精简为单 env，不再指定 `upload_protocol`；
- **6.7**（历史）：签名按协议判意图（arduino 回 `1E 95 0A` 拒绝、stk500v1 回
  `1E 95 0F` 放行），无需 `-F`；
- **6.6**（历史）：内置 optiboot（`src/boot_image.h`），`'Q'` 时自动补写并读回校验。

## 故障排查

**所有命令一律回 `0x15`（STK_NOSYNC），连 `20` 都不回 `14`**：编程器卡在上一次
`P` 的 SWD 流程里，状态机不再按包解析。**拔插一次 USB**（跳帽短接，上电复位）让
app 重起即恢复；按板载 RESET 不行（外部复位会让 optiboot 停在等待循环）。target
未上电时发 `P` 最容易触发。

**UNIVERSAL 必须发 6 字节**：`0x56` + 4 个参数 + `0x20`。少一个参数字节，`fill(4)`
会把 `0x20` 当第四个参数吃掉，随后 `breply()` 永久等 EOP，后续命令全部错位成 `0x15`。

## 已知限制

- **EEPROM 读写未实现**：`eeprom_read_page()` 固定回 0xFF，`write_eeprom_chunk()`
  只做延时。只支持 flash；
- `LGTISPClass::begin()` 走 `start_pmode(0)`（读模式），读 flash 时有前 1 KB 读不全
  的历史限制（代码注释里记着）；
- 只面向 LGT8FX8P 系列；不支持 ATmega 原生 ISP（没有 SPI 编程路径）；
- `fill()` 对超过 128 字节的页做了截断保护，STK500 正常页大小 128 字节，不触发。

## 文档

- `docs/wiring-diagram.svg` / `.png`：简化接线图（矢量源 + 渲染图），README 内嵌 PNG；
- `docs/notes_bootloader.md`：完整历史研究记录（旧 SLT-LGT-ISP 19200 档、假验证判据、
  57600/115200 两版 optiboot 等），2026-12-06 自 NAS-SVN 归档目录迁入。
- `docs/troubleshooting.md`：实机排障记录（空白板刷写后无输出、ijmp 字寻址结论、
  前 1KB 读限制）。

### SVG 转 PNG

本机无 Inkscape / ImageMagick / rsvg，用 headless Chrome 按 2 倍分辨率渲染
（先建一个 1200×880 的 HTML 包装页嵌入 SVG）：

```
chrome --headless --disable-gpu --hide-scrollbars ^
  --force-device-scale-factor=2 --window-size=1200,880 ^
  --default-background-color=FFFFFFFF ^
  --screenshot=docs/wiring-diagram.png ^
  file:///D:/.../docs/wiring-diagram-wrapper.html
```

输出 2400×1760 的 PNG。原始接线照片（`docs/*.jpg`）与包装页仅留本地，已在
`.gitignore` 排除，不发布。

## 参考

- avrdude 源码（arduino.c / stk500.c / avr.c）：<https://github.com/avrdudes/avrdude>
- 签名 `1E 95 0F` 三器件共用：<https://github.com/avrdudes/avrdude/issues/2007>
- nulllab arduino_nulllab：<https://github.com/nulllaborg/arduino_nulllab>
- LGT-Open-ISP：<https://github.com/nulllaborg/LGT-Open-ISP>
- LarduinoISP：<https://github.com/LGTMCU/LarduinoISP>
- 板级配置（PlatformIO lgt8f 平台）：`~/.platformio/platforms/lgt8f/boards/LGT8F328P.json`
