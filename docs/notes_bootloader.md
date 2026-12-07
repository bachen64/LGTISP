# LGT8F328P Nano — PlatformIO 烧录 Bootloader 记录

> **归档说明（2026-12-06）**：本文件是按时间累积的历史研究记录，已迁入本工程 `docs/`。下文第 6–8 节中关于"协议当意图、arduino/stk500v1 分档、勿用stk500v1 烧 app"等结论，反映的是**旧 SLT-LGT-ISP 与 6.7 及以前固件**的状态；
> 自 **6.8 固件**起两种协议统一回 `1E 95 0F`、单 env 全自动补写 optiboot，当前工作流以工程根目录 `README.md` 为准。历史事实与踩坑记录仍然有效，请勿据旧口径回退配置。

> 本机实测环境：Windows，PlatformIO 第三方平台 `lgt8f`（darkautism/pio-lgt8fx v1.0.3）+ `framework-lgt8fx` 2.0.7。
> 板：LGT8F328P Nano（丝印 V3.1 / 328P-LQFP32）；编程器：SLT-LGT-ISP。

## 1. 实测可用参数（本机，2026-10-22 验证通过）

| 项         | 值                                                             | 说明                                                          |
| ---------- | -------------------------------------------------------------- | ------------------------------------------------------------- |
| 编程器端口 | `COM4`                                                         | 板载 CH340 口为 COM3，勿混用；重插后须在设备管理器核对 COM 号 |
| 协议       | `stk500v1`                                                     | 串口 AVR ISP                                                  |
| 波特率     | `19200`                                                        | 普通 LGTISP 档；非 115200 / 1 Mbps                            |
| 片型       | `m328p`（`atmega328p` 亦可）                                   | 签名 `1E 95 0F` 同时对应 ATmega328P 与 LGT8F328P              |
| 引导 hex   | `framework-lgt8fx/bootloaders/lgt8fx8p/optiboot_lgt8f328p.hex` | 写入 30720 字节，校验 verified                                |

握手与写入 avrdude 命令（参数列表直传，避免 shell 引号问题）：

```
avrdude.exe -C avrdude.conf -p m328p -c stk500v1 -P COM4 -b 19200 \
  -U flash:w:<optiboot_lgt8f328p.hex>:i
```

结果：擦除 → 写入 30720 字节 → `30720 bytes of flash verified`，exit 0。

## 2. PlatformIO 自定义 bootloader target

第三方 `lgt8f` 平台 `builder/main.py` 只注册了 `upload` / `uploadeep` / `program` 三个别名，
**没有内置 `bootloader` target**；`program` 写的是当前编译出的 sketch hex，不是引导 hex。

本工程用 `extra_script.py` 注册了 `bootloader` 别名，经外部 ISP 编程器用内置 avrdude 写引导 hex。

调用：

```
pio run -t bootloader
```

`platformio.ini`（`[env]` 基段）可覆盖的自定义项：

```ini
custom_programmer = stk500v1     ; 或 jtag2isp / usbasp ...
custom_programmer_port = COM4    ; 或 usb
custom_programmer_baud = 19200   ; 串口编程器才需要
custom_avrdude_force = no        ; yes = 加 -F 忽略签名不符
```

## 3. 踩过的坑（勿重复试）

1. **PowerShell 下 `-U` 文件路径被吃掉**：`-U "flash:w:$hex:i"` 经 PowerShell 传参给原生 exe 时，
   出现 `reading input file ""` / `error opening : Invalid argument` / `can't determine file format for ,`，
   即 hex 文件名未传入。解决：用 Python `subprocess.run(args_list)` 以参数列表直传，不经 shell 引号解析。
2. **avrdude 6.3 配置缺口**：本机 `tool-avrdude` 的 `avrdude.conf` 不含 `arduino_as_isp` / `larduinoisp`
   协议段，也不含专用 `lgt8f328p` part；片型用 `m328p` 即可。
3. **协议/波特率需逐个扫**：本机 `jtag2isp/usb` 无对应 libusb 设备；`arduino`、`arduinoisp`、
   `jtag2isp`、115200 / 57600 / 38400 / 9600 均未同步；仅 `stk500v1 @19200` 握手成功。
4. **不要假设 `pio run -t bootloader` 是平台内置 target**——第三方平台未注册，需 `extra_script.py` 挂载。
5. **LGT 无标准熔丝位**：引导流程只写 flash，不写 lfuse/hfuse/efuse/lock；与 nulllab `platform.txt`
   的 `bootloader.pattern` 口径一致。

## 4. 参考来源

- nulllab 上游 `programmers.txt`：`https://github.com/nulllaborg/arduino_nulllab`
  （`lgtmkii` = jtag2isp/usb；`arduinoasisp` = stk500v1/19200；`nulllab_lgtswd_asisp` = stk500v1/1 Mbps）
- LGT-Open-ISP 固件工程：`https://github.com/nulllaborg/LGT-Open-ISP`
  （经编程器上传走 stk500v1/115200，须先短接 UPLOAD 跳线；普通 LGTISP 档 19200）
- LarduinoISP：`https://github.com/LGTMCU/LarduinoISP`
- 签名 `1E950F` 共通说明：avrdude issue #2007 `https://github.com/avrdudes/avrdude/issues/2007`

## 5. 复核口径

- 板卡/引导 hex 路径：`~/.platformio/platforms/lgt8f/boards/LGT8F328P.json`
  与 `~/.platformio/packages/framework-lgt8fx/bootloaders/`
- avrdude：`~/.platformio/packages/tool-avrdude/avrdude.exe`（6.3，2016-09-12 编译）

## 6. 2026-11-26 复盘：六次「假失败」的真相（重要，优先读）

同一天在两块板上连续做了 6 次 ISP 烧录，每次都报 `verified`，但每次「新会话独立读回」都失败：

| #   | 命令结构              | 写入报告         | 独立读回                |
| --- | --------------------- | ---------------- | ----------------------- |
| 1   | 6.3 / m328p / -e      | 30720 B verified | 全 0xFF                 |
| 2   | 6.3 / m328p / -e      | 30720 B verified | 全 0xFF                 |
| 3   | 8.0 / lgt8f328p       | 1002 B verified  | 13 B（仅 EOF）          |
| 4   | 8.3 / lgt328p         | 1002 B verified  | 0 字节                  |
| 5   | 8.3 / lgt328p         | 1002 B verified  | 13 B（仅 EOF）          |
| 6   | 6.3 / atmega328p / -D | 8602 B verified  | `0xff != 0x0c` @ 0x0000 |

**结论：这些「失败」是读功能的假阴性，不是写失败。芯片实际被正常擦除、正常写入。**

### 判据错在哪里

SLT-LGT-ISP 在 STK500v1 下的 **flash 读命令不被支持**（`flash:r` / `flash:v` 恒返回 0xFF 或空），
所以「写入后读回比对」在这一侧永远是假失败。而擦除与写入都是真实生效的。

### 三个可靠判据（不依赖不可信的 ISP 读取）

1. **LED 行为**：整片擦除（`-e`）后 LED 停止闪烁 = 擦除真生效；再烧回固件恢复闪烁 = 写入真生效。
2. **串口握手**：bootloader 在芯片里 → 串口发 `0x30 0x20` 回 `0x14 0x10`（STK_INSYNC + STK_OK）。
3. **走 bootloader 的 verify 可信**：`-c arduino` 上传时的 `8602 bytes of flash verified` 是有效的，
   因为这条路径用的是 bootloader 自己的读命令，不经过编程器的读。

### 必要条件：板子必须插自己的 USB

只靠编程器 6 针里的 VCC 供电时，能读签名（低功耗）但写 flash 不稳定；
插上板载 CH340 的 USB 线后一切正常。

### 端口会变

重插 USB 后，板载串口从 COM3 变成 **COM5**（Windows 重新枚举）。
`upload_port` / `monitor_port` 每次都要按设备管理器核对，不要沿用旧值。

### 最终可用流程（2026-11-26 实测通过）

1. **ISP 烧 bootloader**（编程器 COM4，stk500v1）：
   `avrdude -p atmega328p -c stk500v1 -P COM4 -b 19200 -D -U flash:w:optiboot_lgt8f328p.hex:i`
2. **串口上传固件**（板载 COM5，走 bootloader，arduino 协议）：
   `avrdude -p atmega328p -c arduino -P COM5 -b 57600 -D -U flash:w:firmware.hex:i`
3. 结果：`8602 bytes of flash written` → `8602 bytes of flash verified` → `[SUCCESS]`，
   `safemode: Fuses OK (E:00, H:00, L:00)`。

对应 `platformio.ini`：

```ini
upload_port = COM5
upload_protocol = arduino
upload_speed = 57600
monitor_port = COM5
monitor_speed = 115200
```

### 对第 1 节的修订

第 1 节的参数（stk500v1 / 19200 / COM4 / m328p）仍然正确，但 **`30720 bytes of flash verified` 不能作为成功证据**——
它只是同会话内的假验证。判断是否真烧成功，请用上面三个可靠判据。

## 7. 铁律：ISP 写固件必擦整片，会毁掉 bootloader（2026-11-26 用户实测）

**实测结论（用户现场验证）**：通过 SLT-LGT-ISP 走 `stk500v1` 刷任何固件时，
**无论加不加 `-D`，芯片都会被整片擦除**，已写入的 bootloader 随之消失。

因此：

1. **`-D` 对这根编程器无效**。`-D` 只是告诉 avrdude「不要发 chip erase 命令」，
   但该编程器的 STK500 固件在页写流程中自己执行了擦除，avrdude 侧的开关管不到它。
2. **写 bootloader 之后，不要再拿编程器写应用固件**——一写就把 BL 擦掉，之后串口上传必然无响应。
3. 这正是「白天有时串口探不到 bootloader」的另一个成因：前一步的 ISP 写固件把 BL 擦了。

### 因此固定的工作流

| 场景                                              | 命令 / 协议                                | 端口 |
| ------------------------------------------------- | ------------------------------------------ | ---- |
| **BL 丢失时**（芯片空、串口不应答）用编程器烧引导 | `stk500v1` @19200，`pio run -t bootloader` | COM4 |
| **日常烧应用固件** 用 bootloader 串口上传         | `arduino` @57600，`pio run -t upload`      | COM5 |

`platformio.ini` 日常应保持：

```ini
upload_port = COM5
upload_protocol = arduino
upload_speed = 57600
```

**不要**为了「更稳」把 `upload_protocol` 改回 `stk500v1` 来烧应用固件——那会连带擦掉 bootloader，
下次就必须重新上编程器，形成反复折腾。

`custom_programmer` / `extra_script.py` 那套（第 2 节）只用于 **恢复引导** 这一件事。

## 8. 最小可用 platformio.ini（2026-11-26 用户实测通过）

```ini
[env:LGT8F328P]
platform = lgt8f
board = LGT8F328P
framework = arduino
monitor_speed = 115200
upload_speed = 115200
```

配一条独立的手工烧 BL 命令（写在注释里即可，不参与构建）：

```
& "$env:USERPROFILE\.platformio\packages\tool-avrdude\avrdude.exe" -p m328p -c stk500v1 -P COM4 -b 19200 `
  -U "flash:w:optiboot\lgt8f328p.hex:i"
```

三条要点：

1. **不写 `upload_protocol`**：由 board 定义默认带 `arduino`（走 bootloader 串口上传），
   不会误走 `stk500v1`，因此天然符合第 7 节「ISP 会擦掉 BL」的铁律。
2. **`upload_speed = 115200` 可用，是因为 bootloader 本身被改成 115200**（用户自编译版本，非自动波特率）：
   标准分发包 `packages\framework-lgt8fx\bootloaders\lgt8fx8p\optiboot_lgt8f328p.hex`（**1002 B**）是 **57600**；
   用户项目内 `Projects\optiboot\lgt8f328p.hex`（**1022 B**）是 **115200**。
   两者数据字节数相差 20 字节，正是波特率配置不同所致（不是格式差异）。

   > 更正：原先推测「optiboot 具备 autobaud、两档都可握手」**不成立**——57600 与 115200 分别对应两个不同版本的固件。
3. **未写 `upload_port`**：PlatformIO 自动扫描串口即可。实际流程中编程器只在第一步（烧引导）时插着，
   之后拔掉，日常上传时系统里只有一个 CH340，自动选口不会错。
   仅当编程器与板载口**同时在线**时才需要临时指定 `upload_port`。
