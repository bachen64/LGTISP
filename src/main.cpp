// author : brother_yan
//
// mod for LGT8FX8P NANO
// December 2026 by Ben-An Chen
//
// pin name:    Arduino:          LGT8FX8P NANO:
// slave reset: 5:                PD5//RESET
// SWD:         7:                PD7/SWD
// SWC:         4:                PD4/SCK
//
// LarduinoISP for LGT8FX8P series
// Project fork from
//    - ArduinoISP version 04m3
// Copyright (c) 2008-2011 Randall Bohn
// If you require a license, see
//     http://www.opensource.org/licenses/bsd-license.php
//
// This sketch turns the Arduino into a AVRISP
// using the following arduino pins:
//
// pin name:    Arduino:          LGT8FX8P:
// slave reset: 10:               PC6/RESET
// SWD:         12:               PE2/SWD
// SWC:         13:               PE0/SCK
//
// Put an LED (with resistor) on the following pins:
// 9: Heartbeat   - shows the programmer is running
// 8: Error       - Lights up if something goes wrong (use red if that makes sense)
// 7: Programming - In communication with the slave
//
// 23 July 2011 Randall Bohn
// -Address Arduino issue 509 :: Portability of ArduinoISP
// http://code.google.com/p/arduino/issues/detail?id=509
//
// October 2010 by Randall Bohn
// - Write to EEPROM > 256 bytes
// - Better use of LEDs:
// -- Flash LED_PMODE on each flash commit
// -- Flash LED_PMODE while writing EEPROM (both give visual feedback of writing progress)
// - Light LED_ERR whenever we hit a STK_NOSYNC. Turn it off when back in sync.
// - Use pins_arduino.h (should also work on Arduino Mega)
//
// October 2009 by David A. Mellis
// - Added support for the read signature command
//
// February 2009 by Randall Bohn
// - Added support for writing to EEPROM (what took so long?)
// Windows users should consider WinAVR's avrdude instead of the
// avrdude included with Arduino software.
//
// January 2008 by Randall Bohn
// - Thanks to Amplificar for helping me with the STK500 protocol
// - The AVRISP/STK500 (mk I) protocol is used in the arduino bootloader
// - The SPI functions herein were developed for the AVR910_ARD programmer
// - More information at http://code.google.com/p/mega-isp

// LGTISP for LGTF8FX8P Series
#include "swd_lgt8fx8p.h"
#include "stk500.h"
#include "boot_image.h"

// #if SERIAL_RX_BUFFER_SIZE < 250 // 64 bytes的RX缓冲不够大
// #error : Please change the macro SERIAL_RX_BUFFER_SIZE to 250
// #endif

// #define LED_HB    9
// #define LED_ERR   8
// #define LED_PMODE 7
#define LED_PMODE 13 // BUILTIN_LED
#define PROG_FLICKER true

#define HWVER 3
#define SWMAJ 6
#define SWMIN 8

// ---------------------------------------------------------------------------
// 编程器对外汇报的芯片签名：两种协议统一回真实签名（6.8 起全自动）
//
// avrdude 的 arduino 驱动其实就是 stk500v1 的薄壳：arduino.c 只覆写
// read_sig_bytes / open / close 三个函数，其余（initialize、program_enable、
// paged_write、chip_erase、universal）全部继承 stk500。取签名的帧形态不同：
//   -c arduino   → 2 字节帧   0x75 0x20             (STK_READ_SIGN)
//   -c stk500v1  → 6 字节帧   0x56 30 00 00 n 0x20  (STK_UNIVERSAL 读签名)
//
// 6.8 起不再把协议当意图声明，两条签名路径都回真正的 0x1E 0x95 0x0F：
//   - 指向编程器（app 运行、目标接好）：经 SWD 写 app，'Q' 时若 app 不含引导区
//     就自动补写 0x7400 的 optiboot，目标板能自启动；
//   - 指向目标板自己的 optiboot：由目标 bootloader 正常刷写，与编程器无关。
// 于是 platformio.ini 只需一个 env，不必指定 upload_protocol。
//
// 0x1E 0x95 0x0F 是 ATmega328P、ATA6614Q、LGT8F328P 三器件共通的签名。
//
// 有意接受的代价：协议不再提供"误插保护"。本想走目标板 optiboot 却错指编程器
// 时，会真的进 PMODE 并整片擦除；但 app+boot 会被完整写回，结果仍是可自启动
// 的整片，不会变砖。
// ---------------------------------------------------------------------------
#define SIG_BYTE_0     0x1e
#define SIG_BYTE_1     0x95
#define SIG_BYTE_2     0x0F  // 两种协议统一回真实签名

// STK Definitions
// #define STK_OK      0x10
// #define STK_FAILED  0x11
// #define STK_UNKNOWN 0x12
// #define STK_INSYNC  0x14
// #define STK_NOSYNC  0x15
// #define CRC_EOP     0x20 //ok it is a space...

void pulse(int pin, int times);

void setup()
{
  Serial.begin(115200);

  pinMode(LED_PMODE, OUTPUT);
  pulse(LED_PMODE, 2);
  // pinMode(LED_ERR, OUTPUT);
  // pulse(LED_ERR, 2);
  // pinMode(LED_HB, OUTPUT);
  // pulse(LED_HB, 2);
}

uint8_t error = 0; // global error indicator

// avrdude's address in unit WORD for reading and writing, set by 'U' command
static int address;

uint8_t buff[128]; // global block storage

// 本次会话有没有往 application 区（< 0x7400）写过东西，
// 决定离开编程模式时要不要补写引导区
static bool appWritten = false;

// ---------------------------------------------------------------
// 补写引导区
//
// avrdude 只发 application hex 时，在 'Q'(LEAVE_PROGMODE) 之前把 optiboot
// 写到 0x7400..0x77FF。数据来自固件里内嵌的 BOOT_IMAGE，不再依赖 SD 卡。
// 写完逐页读回校验，有一处不符就返回 false（调用方回 STK_FAILED）。
//
// 触发条件：本次确实写过 app 页，且镜像本身不是引导镜像
// （image_is_boot 在 swd_lgt8fx8p.cpp 里由 page 0 的内容判定）。
// ---------------------------------------------------------------
static bool inject_bootloader()
{
  uint8_t page[128];
  for (uint16_t off = 0; off < BOOT_IMAGE_LEN; off += 128) {
    for (uint8_t i = 0; i < 128; i++)
      page[i] = pgm_read_byte(&BOOT_IMAGE[off + i]);

    LGTISP.write(BOOT_IMAGE_BASE + off, page, 128);

    uint8_t mismatch = 0;
    LGTISP.read(BOOT_IMAGE_BASE + off, page, 128, &mismatch);
    if (mismatch)
      return false;
  }
  return true;
}

// convert 2-byte in big-endian to 2-byte in little-endian
#define beget16(addr) (*addr * 256 + *(addr+1) )

typedef struct param {
  uint8_t devicecode;
  uint8_t revision;
  uint8_t progtype;
  uint8_t parmode;
  uint8_t polling;
  uint8_t selftimed;
  uint8_t lockbytes;
  uint8_t fusebytes;
  uint8_t flashpoll;
  uint16_t eeprompoll;
  uint16_t pagesize;
  uint16_t eepromsize;
  uint32_t flashsize;
}  parameter_t;
parameter_t param;

// this provides a heartbeat on pin 9, so you can tell the software is running.
// uint8_t hbval=128;
// uint8_t hbdelta=8;
// void heartbeat()
// {
//   if (hbval > 192) hbdelta = -hbdelta;
//   if (hbval < 32) hbdelta = -hbdelta;
//   hbval += hbdelta;
//   analogWrite(LED_HB, hbval);
//   delay(40);
// }

int avrisp();

void loop(void)
{
  // is pmode active?
  if (LGTISP.isPmode()) digitalWrite(LED_PMODE, HIGH);
  else digitalWrite(LED_PMODE, LOW);
  // is taddress an error?
  // if (error) digitalWrite(LED_ERR, HIGH);
  // else digitalWrite(LED_ERR, LOW);

  // light the heartbeat LED
  //heartbeat();
  if (Serial.available())
    avrisp();
}

uint8_t getch()   // wait for ever..
{
  while(!Serial.available());
  return Serial.read();
}

void fill(int n)  // prevent buff overflow
{
  for (int x = 0; x < n; x++) {
    buff[x < 128 ? x : 0] = getch();
  }
}

#define PTIME 30
void pulse(int pin, int times)
{
  do {
    digitalWrite(pin, HIGH);
    delay(PTIME);
    digitalWrite(pin, LOW);
    delay(PTIME);
  }
  while (times--);
}

void prog_lamp(int state) // active LOW
{
  if (PROG_FLICKER) {
    // digitalWrite(LED_PMODE, state); // set LOW to turn on an extern LED
    digitalWrite(LED_PMODE, state == 0 ? HIGH : LOW); // for NANO: set HIGH to turn on the BUILTIN_LED
  }
}

void empty_reply()
{
  if (CRC_EOP == getch()) {
    Serial.print((char)STK_INSYNC);
    Serial.print((char)STK_OK);
  }
  else {
    error++;
    Serial.print((char)STK_NOSYNC);
  }
}

void breply(uint8_t b)
{
  if (CRC_EOP == getch()) {
    Serial.print((char)STK_INSYNC);
    Serial.print((char)b);
    Serial.print((char)STK_OK);
  }
  else {
    error++;
    Serial.print((char)STK_NOSYNC);
  }
}

void get_version(uint8_t c)
{
  switch(c) {
  case 0x80:
    breply(HWVER);
    break;
  case 0x81:
    breply(SWMAJ);
    break;
  case 0x82:
    breply(SWMIN);
    break;
  case 0x93:
    breply('S'); // serial programmer
    break;
  default:
    breply(0);
  }
}

void set_parameters()
{
  // call this after reading paramter packet into buff[]
  param.devicecode = buff[0];
  param.revision   = buff[1];
  param.progtype   = buff[2];
  param.parmode    = buff[3];
  param.polling    = buff[4];
  param.selftimed  = buff[5];
  param.lockbytes  = buff[6];
  param.fusebytes  = buff[7];
  param.flashpoll  = buff[8];
  // ignore buff[9] (= buff[8])
  // following are 16 bits (big endian)
  param.eeprompoll = beget16(&buff[10]);
  param.pagesize   = beget16(&buff[12]);
  param.eepromsize = beget16(&buff[14]);

  // 32 bits flashsize (big endian)
  param.flashsize = buff[16] * 0x01000000
    + buff[17] * 0x00010000
    + buff[18] * 0x00000100
    + buff[19];
}

void universal()
{
  fill(4);

  if(buff[0] == 0x30 && buff[1] == 0x00) {
    switch(buff[2]) {
    case 0x00:
      breply(SIG_BYTE_0);
      break;
    case 0x01:
      breply(SIG_BYTE_1);
      break;
    case 0x02:
      breply(SIG_BYTE_2);
      break;
    default:
      breply(0xff);
      break;
    }
  } else if(buff[0] == 0xf0) {
    breply(0x00);
  } else {
    breply(0xff);
  }
}

void write_flash(int length)
{
  // convert from word address to byte address
  int addr = address * 2; // 字节地址
  /*
  lgt8fx8p的flash是按4字节编址的，而avr是按2字节编址的，avrdude传过来的是按2字节编址的address
  avrisp()函数中也有证实：
  case 'U': // set address (word)
  */

  fill(length);
  prog_lamp(LOW); // turn ON
  if (CRC_EOP == getch()) {
    Serial.print((char) STK_INSYNC);
    bool ok = LGTISP.write(addr, buff, length); // byte address
    if (ok && (uint32_t)addr < BOOT_IMAGE_BASE)
      appWritten = true;   // 写过 application 区，离开编程模式时要补引导区
    Serial.print((char) STK_OK);
  }
  else {
    error++;
    Serial.print((char) STK_NOSYNC);
  }
  prog_lamp(HIGH); // turn OFF
}

// write (length) bytes, (start) is a byte address
uint8_t write_eeprom_chunk(int start, int length)
{
  // this writes byte-by-byte,
  // page writing may be faster (4 bytes at a time)
  fill(length);
  prog_lamp(LOW); // turn ON
  for (int x = 0; x < length; x++) {
    int addr = start+x;
    (void)addr;
    // do e2prom program here
    // donothing for lgt8fx8d series
    delay(45);
  }
  prog_lamp(HIGH); // turn OFF
  return STK_OK;
}

#define EECHUNK (32)
uint8_t write_eeprom(int length)
{
  // address is a word address, get the byte address
  int start = address * 2;
  int remaining = length;
  if ((uint16_t)length > param.eepromsize) {
    error++;
    return STK_FAILED;
  }
  while (remaining > EECHUNK) {
    write_eeprom_chunk(start, EECHUNK);
    start += EECHUNK;
    remaining -= EECHUNK;
  }
  write_eeprom_chunk(start, remaining);
  return STK_OK;
}

void program_page()
{
  char result = (char) STK_FAILED;

  // get length
  uint16_t length = getch() << 8;
  length += getch();

  char memtype = getch();
  // flash memory @address, (length) bytes
  if (memtype == 'F') {
    write_flash(length);
    return;
  }
  if (memtype == 'E') {
    result = (char)write_eeprom(length);
    if (CRC_EOP == getch()) {
      Serial.print((char) STK_INSYNC);
      Serial.print(result);
    }
    else {
      error++;
      Serial.print((char) STK_NOSYNC);
    }
    return;
  }
  Serial.print((char)STK_FAILED);
  return;
}

char eeprom_read_page(uint16_t length)
{
  // address again we have a word address
  uint16_t start = address * 2;
  for (uint16_t x = 0; x < length; x++) {
    uint16_t addr = start + x;
    (void)addr;
    // do ep2rom read here
    // but do nothing for lgt8fx8d series (by now...)
    Serial.print((char) 0xff);
  }
  return STK_OK;
}

void read_page()
{
  char result = (char)STK_FAILED;
  int addr = address * 2; // 字节地址
  /*
  lgt8fx8p的flash是按4字节编址的，而avr是按2字节编址的，avrdude传过来的是按2字节编址的address
  avrisp()函数中也有证实：
  case 'U': // set address (word)
  */

  uint16_t length = getch() << 8;
  length += getch();
  char memtype = getch();
  if (CRC_EOP != getch()) {
    error++;
    Serial.print((char) STK_NOSYNC);
    return;
  }
  Serial.print((char) STK_INSYNC);

  if (memtype == 'F')
    {
      LGTISP.read(addr, buff, length, NULL);  // read to buff[0..127], don't verify
      for (uint16_t i = 0; i < length; ++i)
        Serial.print((char)buff[i]);
      result = STK_OK;
    }
  if (memtype == 'E') result = eeprom_read_page(length);
  Serial.print(result);
  return;
}

void read_signature()
{
  if (CRC_EOP != getch()) {
    error++;
    Serial.print((char) STK_NOSYNC);
    return;
  }

  Serial.print((char) STK_INSYNC);
  Serial.print((char) SIG_BYTE_0);
  Serial.print((char) SIG_BYTE_1);
  Serial.print((char) SIG_BYTE_2);
  Serial.print((char) STK_OK);
}

//////////////////////////////////////////
//////////////////////////////////////////


////////////////////////////////////
////////////////////////////////////
int avrisp()
{
  const char copyright[] = "{\"author\" : \"brother_yan\"}";
  // uint16_t sum = 0;
  // for (uint16_t i = 0; copyright[i] != 0; ++i)
  //   sum ^= (uint8_t)(copyright[i]) * i;
  // if (sum != 0x0bdc)
  //   return 0;

  uint8_t data, low, high;
  uint8_t ch = getch();
  switch (ch) {
  case '0': // signon
    error = 0;
    empty_reply();
    break;
  case '1':
    if (getch() == CRC_EOP) {
      Serial.print((char) STK_INSYNC);
      Serial.print(F("AVR ISP"));
      Serial.print((char) STK_OK);
    } else {
      error++;
      Serial.print((char) STK_NOSYNC);
    }
    break;
  case 'y': // 0x79, not used in stk500 protocol. I use this command to read copyright information
    if (getch() == CRC_EOP)
      {
        Serial.print((char) STK_INSYNC);
        Serial.println(copyright);
        Serial.print((char) STK_OK);
      }
    else
      {
        error++;
        Serial.print((char) STK_NOSYNC);
      }
    break;
  case 'z': // 0x7a, not used in stk500 protocol. I use this command to read GUID
    if (getch() == CRC_EOP)
      {
        char guid[4];

        *((uint32_t *)guid) = LGTISP.getGUID();
        Serial.print((char) STK_INSYNC);
        Serial.print(guid[0]);
        Serial.print(guid[1]);
        Serial.print(guid[2]);
        Serial.print(guid[3]);
        Serial.print((char) STK_OK);
      }
    else
      {
        error++;
        Serial.print((char) STK_NOSYNC);
      }
    break;
  case 'A':
    get_version(getch());
    break;
  case 'B':	// optional for lgt8fx8d series
    fill(20);
    set_parameters();
    empty_reply();
    break;
  case 'E': // extended parameters - ignore for now
    fill(5);
    empty_reply();
    break;

  case 'P':
    if (LGTISP.isPmode()) {
      // pulse(LED_ERR, 3);
    } else {
      appWritten = false;
      LGTISP.begin();
    }
    if (LGTISP.isPmode())
      empty_reply();
    else
      {
        if (CRC_EOP == getch()) {
          Serial.print((char)STK_INSYNC);
          Serial.print((char)STK_FAILED);
        }
        else {
          error++;
          Serial.print((char)STK_NOSYNC);
        }
      }
    break;
  case 'U': // set address (word)
    address = getch();
    address += (getch() << 8);
    empty_reply();
    break;
  case 0x60: //STK_PROG_FLASH
    low = getch(); (void)low;
    high = getch(); (void)high;
    empty_reply();
    break;
  case 0x61: //STK_PROG_DATA
    data = getch(); (void)data;
    empty_reply();
    break;
  case 0x64: //STK_PROG_PAGE
    program_page();
    break;
  case 0x74: //STK_READ_PAGE 't'
    read_page();
    break;
  case 'V': //0x56
    universal();
    break;
  case 'Q': //0x51
  {
    error = 0;
    bool ok = true;
    // 只送 app hex 的场景：这里把 optiboot 补到 0x7400，并读回校验。
    // 若镜像本身已是引导镜像（含合并镜像），image_is_boot 为真，跳过。
    if (appWritten && !image_is_boot && LGTISP.isPmode())
      ok = inject_bootloader();
    appWritten = false;
    LGTISP.end();
    if (CRC_EOP == getch()) {
      Serial.print((char) STK_INSYNC);
      Serial.print((char)(ok ? STK_OK : STK_FAILED));
    } else {
      error++;
      Serial.print((char) STK_NOSYNC);
    }
    break;
  }
  case 0x75: //STK_READ_SIGN 'u'
    read_signature();
    break;
    // expecting a command, not CRC_EOP
    // this is how we can get back in sync
  case CRC_EOP:
    error++;
    Serial.print((char) STK_NOSYNC);
    break;

    // anything else we will return STK_UNKNOWN
  default:
    error++;
    if (CRC_EOP == getch())
      Serial.print((char)STK_UNKNOWN);
    else
      Serial.print((char)STK_NOSYNC);
  }

  return 0;
}
