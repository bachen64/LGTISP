#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
从 optiboot hex 生成 src/boot_image.h —— 把 0x7400..0x77FF 的引导区固化成
PROGMEM 数组，编进编程器固件里。

这样编程器不再需要 SD 卡：avrdude 只发 application hex，编程器在
LEAVE_PROGMODE('Q') 时把这段引导区补写到 0x7400，并做一次读回校验。

重新生成：
    python tools/gen_boot_image.py
（默认读 firmware/optiboot_lgt8f328p.hex，写 src/boot_image.h）
"""

import argparse
import hashlib
import os
import sys

BASE = 0x7400
LEN = 0x400        # 0x7400..0x77FF


def parse_hex(path):
    data = {}
    for line in open(path, 'r', encoding='utf-8'):
        line = line.strip()
        if not line.startswith(':'):
            continue
        raw = bytes.fromhex(line[1:])
        cnt, addr, rtype = raw[0], (raw[1] << 8) | raw[2], raw[3]
        if rtype == 0:
            for i, v in enumerate(raw[4:4 + cnt]):
                data[addr + i] = v
        elif rtype == 1:
            break
    return data


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    proj = os.path.dirname(here)
    ap = argparse.ArgumentParser()
    ap.add_argument('--hex', default=os.path.join(proj, 'firmware', 'optiboot_lgt8f328p.hex'))
    ap.add_argument('--out', default=os.path.join(proj, 'src', 'boot_image.h'))
    args = ap.parse_args()

    d = parse_hex(args.hex)
    body = [a for a in d if a >= BASE]
    if not body:
        sys.exit('hex 里没有 0x%04X 以后的内容' % BASE)
    lo, hi = min(body), max(body)
    if lo != BASE or hi >= BASE + LEN:
        sys.exit('引导区范围异常：0x%04X..0x%04X，期望 0x%04X..0x%04X'
                 % (lo, hi, BASE, BASE + LEN - 1))

    blob = bytes(d.get(BASE + i, 0xFF) for i in range(LEN))
    if blob[0:4] == bytes([0x0C, 0x94, 0x00, 0x3A]):
        pass  # 0x7400 处本就是 boot 入口，正常
    md5 = hashlib.md5(blob).hexdigest()

    lines = []
    lines.append('// 由 tools/gen_boot_image.py 自动生成，请勿手改。')
    lines.append('// 来源：%s' % os.path.basename(args.hex))
    lines.append('// 区间：0x%04X..0x%04X（%d 字节，未覆盖处补 0xFF）' % (BASE, BASE + LEN - 1, LEN))
    lines.append('// md5 ：%s' % md5)
    lines.append('')
    lines.append('#ifndef _BOOT_IMAGE_H_')
    lines.append('#define _BOOT_IMAGE_H_')
    lines.append('')
    lines.append('#include <Arduino.h>')
    lines.append('')
    lines.append('#define BOOT_IMAGE_BASE 0x%04XUL' % BASE)
    lines.append('#define BOOT_IMAGE_LEN  %d' % LEN)
    lines.append('')
    lines.append('const uint8_t BOOT_IMAGE[BOOT_IMAGE_LEN] PROGMEM = {')
    for off in range(0, LEN, 16):
        chunk = blob[off:off + 16]
        lines.append('  ' + ', '.join('0x%02X' % b for b in chunk) + ',')
    lines.append('};')
    lines.append('')
    lines.append('#endif')
    lines.append('')

    with open(args.out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines))

    print('written %s' % args.out)
    print('  base=0x%04X len=%d md5=%s' % (BASE, LEN, md5))
    print('  0x7400 起始 4 字节: %s' % blob[0:4].hex(' ').upper())
    print('  0x77FE 结束 2 字节: %s' % blob[-2:].hex(' ').upper())
    return 0


if __name__ == '__main__':
    sys.exit(main())
