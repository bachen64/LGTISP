#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
把 PlatformIO 编出来的 application hex 与 LGT8FX8P 的 optiboot hex 合并成
一个可直接用编程器 SWD 烧写的单一镜像，供 avrdude 一次写完。

背景
----
LGT8FX8P 的 optiboot 住在 0x7400 起的引导区，芯片复位后从 0x0000 取向量，
所以 0x0000 必须是一条 jmp 0x7400。optiboot 决定不升级时，跳回的是
**WDT 向量槽 0x0018**（optiboot.c 里 "Jump to WDT vector" + ijmp），
因此 application 原来的 4 字节复位向量必须搬到 0x0018。

这一步和固件里的 LIVE_PATCH_CODE、以及 optiboot 自己在写 page 0 时做的
live patch 完全等价，只是搬到了 PC 上离线做。

用法
----
  python tools/make_image.py
  python tools/make_image.py --app .pio/build/LGTISP/firmware.hex ^
                             --boot firmware/optiboot_lgt8f328p.hex ^
                             --out  .pio/build/LGTISP/firmware_full.hex

合并后的镜像：
  0x0000..0x0003   jmp 0x7400            （来自 boot hex）
  0x0004..         application 正文      （来自 app hex，跳过它自己的 0x0000..0x0003）
  0x0018..0x001B   app 原复位向量        （搬移而来）
  0x7400..0x77FF   optiboot 本体         （来自 boot hex）
"""

import argparse
import os
import sys

PATCH_ADDR = 0x18          # WDT 向量槽 = 24 字节
RESET_ADDR = 0x00
JMP_BOOT = bytes([0x0C, 0x94, 0x00, 0x3A])   # jmp 0x7400


def parse_hex(path):
    """返回 {地址: 字节}，只处理 data 记录（type 00）。"""
    data = {}
    for lineno, line in enumerate(open(path, 'r', encoding='utf-8'), 1):
        line = line.strip()
        if not line.startswith(':'):
            continue
        try:
            raw = bytes.fromhex(line[1:])
        except ValueError:
            raise SystemExit('%s:%d 不是合法的 Intel HEX 行' % (path, lineno))
        cnt, addr, rtype = raw[0], (raw[1] << 8) | raw[2], raw[3]
        payload = raw[4:4 + cnt]
        if rtype == 0:
            for i, v in enumerate(payload):
                data[addr + i] = v
        elif rtype == 1:
            break
    if not data:
        raise SystemExit('%s 里没有数据记录' % path)
    return data


def runs(data):
    """把地址集合切成连续区间，返回 [(start, end_exclusive), ...]。"""
    ks = sorted(data)
    out = []
    s = prev = ks[0]
    for a in ks[1:]:
        if a != prev + 1:
            out.append((s, prev + 1))
            s = a
        prev = a
    out.append((s, prev + 1))
    return out


def write_hex(path, data):
    lines = []
    for start, end in runs(data):
        a = start
        while a < end:
            n = min(16, end - a)
            rec = [n, (a >> 8) & 0xFF, a & 0xFF, 0]
            rec += [data[a + i] for i in range(n)]
            chk = (0x100 - (sum(rec) & 0xFF)) & 0xFF
            lines.append(':' + ''.join('%02X' % b for b in rec) + '%02X' % chk)
            a += n
    lines.append(':00000001FF')
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    proj = os.path.dirname(here)
    ap = argparse.ArgumentParser(description='合并 app hex + optiboot hex')
    ap.add_argument('--app', default=os.path.join(
        proj, '.pio', 'build', 'LGTISP', 'firmware.hex'))
    ap.add_argument('--boot', default=os.path.join(
        proj, 'firmware', 'optiboot_lgt8f328p.hex'))
    ap.add_argument('--out', default=os.path.join(
        proj, '.pio', 'build', 'LGTISP', 'firmware_full.hex'))
    ap.add_argument('--no-patch', action='store_true',
                    help='不搬复位向量（仅当 app 已经是引导+应用的合并镜像时用）')
    args = ap.parse_args()

    app = parse_hex(args.app)
    boot = parse_hex(args.boot)

    # 引导区起点：boot hex 里除 0x0000..0x0003 之外的最低地址
    boot_body = sorted(a for a in boot if a >= 4)
    if not boot_body:
        raise SystemExit('boot hex 里除复位向量外没有内容')
    boot_base = boot_body[0]
    boot_end = max(boot) + 1

    app_lo, app_hi = min(app), max(app) + 1

    if app_hi > boot_base:
        raise SystemExit('app 上界 0x%04X 越过引导区起点 0x%04X' % (app_hi, boot_base))

    vec = bytes(app.get(RESET_ADDR + i, 0xFF) for i in range(4))
    already_boot_img = (vec == JMP_BOOT)

    merged = {}
    # 1) boot hex 自带的 0x0000 向量 + 引导体
    for a, v in boot.items():
        merged[a] = v
    # 2) app 正文，跳过它自己的 0x0000..0x0003
    for a, v in app.items():
        if a < 4:
            continue
        merged[a] = v
    # 3) 把 app 的复位向量搬到 WDT 槽
    if not args.no_patch and not already_boot_img:
        for i in range(4):
            merged[PATCH_ADDR + i] = vec[i]

    write_hex(args.out, merged)

    print('app  : %s' % args.app)
    print('       0x%04X..0x%04X  %d bytes' % (app_lo, app_hi - 1, len(app)))
    print('boot : %s' % args.boot)
    print('       0x%04X..0x%04X  %d bytes（另含 0x0000 的 jmp）'
          % (boot_base, boot_end - 1, len([a for a in boot if a >= 4])))
    print('patch: app 复位向量 %s -> 0x%04X' % (vec.hex(' ').upper(), PATCH_ADDR)
          if not args.no_patch and not already_boot_img else
          'patch: 跳过（app 本身已是带 jmp 的引导镜像，或 --no-patch）')
    print('out  : %s  %d bytes, %d 个连续区间'
          % (args.out, len(merged), len(runs(merged))))
    for s, e in runs(merged):
        print('       0x%04X..0x%04X  %5d B' % (s, e - 1, e - s))
    return 0


if __name__ == '__main__':
    sys.exit(main())
